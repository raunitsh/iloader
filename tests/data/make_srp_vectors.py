#!/usr/bin/env python3
"""Writes tests/data/srp_vectors.plist: SRP-6a values computed the way pysrp does with
rfc5054_enable() and no_username_in_x() (the GrandSlam configuration), independently of the C++ code.
A server side is simulated so that B is a genuine server value for a known verifier."""
import hashlib, os, plistlib, sys

N = int("AC6BDB41324A9A9BF166DE5E1389582FAF72B6651987EE07FC3192943DB56050A37329CBB4A099ED8193E0757767A13DD52312AB4B03310DCD7F48A9DA04FD50E8083969EDB767B0CF6095179A163AB3661A05FBD5FAAAE82918A9962F0B93B855F97993EC975EEAA80D740ADBF4FF747359D041D5C33EA71D281E446B14773BCA97B43A23FB801676BD207A436C6481F1D2B9078717461A5B9D32E688F87748544523B524B0D57D5EA77A2775D2ECFA032CFBDBF52FB3786160279004E57AE6AF874E7303CE53299CCC041C7BC308D82A5698F3A8D0C38271AE35F8E9DBFBB694B5C803D89F7AE435DE236D525F54759B65E372FCD68EF20FA7111F9E4AFF73", 16)
g = 2
def lb(n): return n.to_bytes((n.bit_length() + 7) // 8, "big")
def pad(n): return n.to_bytes(256, "big")
def H(*parts): h = hashlib.sha256(); [h.update(p if isinstance(p, bytes) else lb(p)) for p in parts]; return h.digest()
def Hi(*parts): return int.from_bytes(H(*parts), "big")

vectors = []
for case in range(4):
    rnd = hashlib.sha256(b"vector %d" % case).digest()
    username = "user%d@example.com" % case
    password = ("correct horse %d" % case).encode()
    # Case 1 uses a salt with a leading zero byte to pin down the "salt as integer" behaviour.
    salt = (b"\x00" + rnd[:15]) if case == 1 else rnd[:16]
    iterations = 1000 + case
    P = hashlib.pbkdf2_hmac("sha256", hashlib.sha256(password).digest(), salt, iterations, 32)
    s = int.from_bytes(salt, "big")
    x = Hi(s, H(b":" + P))
    v = pow(g, x, N)
    k = Hi(pad(N), pad(g))
    a = int.from_bytes(hashlib.sha256(rnd + b"a").digest(), "big")
    b = int.from_bytes(hashlib.sha256(rnd + b"b").digest(), "big")
    A = pow(g, a, N)
    B = (k * v + pow(g, b, N)) % N
    u = Hi(pad(A), pad(B))
    S_client = pow((B - k * v) % N, a + u * x, N)
    S_server = pow(A * pow(v, u, N), b, N)
    assert S_client == S_server
    K = H(S_client)
    hN, hg = H(N), H(pad(g))
    M1 = H(bytes(i ^ j for i, j in zip(hN, hg)), H(username.encode()), s, A, B, K)
    M2 = H(A, M1, K)
    vectors.append({"username": username, "password": password.decode(), "salt": salt, "iterations": iterations,
                    "password_key": P, "a": lb(a).rjust(32, b"\0"), "A": lb(A), "B": lb(B), "K": K, "M1": M1, "M2": M2})
open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "srp_vectors.plist"), "wb").write(plistlib.dumps({"vectors": vectors}))
print("wrote %d vectors" % len(vectors))
