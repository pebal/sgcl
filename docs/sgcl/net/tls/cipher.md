[sgcl](../../README.md) › [net](../README.md) › [tls](README.md)

# sgcl::net::tls::cipher

```cpp
#include <sgcl/net/tls.h>

namespace sgcl::net::tls {
    enum class cipher : uint16_t {
        aes_128_gcm_sha256 = 0x1301,
        aes_256_gcm_sha384 = 0x1302,
        chacha20_poly1305_sha256 = 0x1303,
        ecdhe_ecdsa_aes_128_gcm_sha256 = 0xC02B,
        ecdhe_ecdsa_aes_256_gcm_sha384 = 0xC02C,
        ecdhe_rsa_aes_128_gcm_sha256 = 0xC02F,
        ecdhe_rsa_aes_256_gcm_sha384 = 0xC030,
        ecdhe_rsa_chacha20_poly1305_sha256 = 0xCCA8,
        ecdhe_ecdsa_chacha20_poly1305_sha256 = 0xCCA9,
    };
}
```

The cipher suites, by their numbers on the wire: TLS 1.3's (RFC 8446 §B.4), the AEAD that seals the records and the
hash of the key schedule, and TLS 1.2's (RFC 5289, RFC 7905), both sides', an ephemeral ECDHE key exchange
signed by an ECDSA (or Ed25519) or an RSA certificate, an AEAD, and the hash of the PRF. A [config](config.md) lists
them in order of preference, `config::ciphers`, by default the three of 1.3 (AES-128-GCM, ChaCha20-Poly1305,
AES-256-GCM) and then the six of 1.2 in the same order of AEADs; a [state](state.md) says which one the handshake
settled on, the first of the server's list the client offers. A client offers the 1.3 suites of its list when it
offers 1.3 and the 1.2 ones when it offers 1.2 ([version](version.md)); a server answers a client of 1.3 with the
first 1.3 suite of its list it offers, and a client of 1.2 with the first 1.2 suite of its list it offers for which
the server has an identity of the suite's kind (RSA for `ecdhe_rsa_*`, ECDSA or Ed25519 for `ecdhe_ecdsa_*`); a
server's list without a 1.2 suite takes no 1.2. Go fixes its TLS 1.3 suites; here a config narrows and reorders them.
Nothing else of 1.2 is spoken, by the NIST SP 800-52r2 profile: no RSA key transport, no DHE, no CBC, AES-CCM, RC4
or 3DES (a client that offers only those is refused with `handshake_failure`). Nor are 1.3's AES-CCM suites,
`TLS_AES_128_CCM_SHA256` and `TLS_AES_128_CCM_8_SHA256`, which RFC 8446 §9.1 does not ask for and Go does not speak: a
client of 1.3 that offers only those is refused with `handshake_failure`. ChaCha20-Poly1305 is not a FIPS
algorithm: a deployment held to SP 800-52r2 or FIPS takes the two ChaCha20 suites of 1.2 out of its list.

| Value | Description |
|---|---|
| `aes_128_gcm_sha256` | `TLS_AES_128_GCM_SHA256`: AES-128 in GCM ([aes_gcm](../../crypto/aes_gcm/README.md)) and SHA-256; first by default |
| `aes_256_gcm_sha384` | `TLS_AES_256_GCM_SHA384`: AES-256 in GCM and SHA-384; last by default |
| `chacha20_poly1305_sha256` | `TLS_CHACHA20_POLY1305_SHA256`: ChaCha20-Poly1305 ([chacha20_poly1305](../../crypto/chacha20_poly1305/README.md)) and SHA-256; second by default |
| `ecdhe_ecdsa_aes_128_gcm_sha256` | TLS 1.2, `TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256`: ECDHE signed by an ECDSA or Ed25519 certificate, AES-128-GCM, the PRF of SHA-256 |
| `ecdhe_ecdsa_aes_256_gcm_sha384` | TLS 1.2, `TLS_ECDHE_ECDSA_WITH_AES_256_GCM_SHA384`: the same with AES-256-GCM and SHA-384 |
| `ecdhe_rsa_aes_128_gcm_sha256` | TLS 1.2, `TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256`: ECDHE signed by an RSA certificate (PKCS #1 v1.5 or PSS), AES-128-GCM, SHA-256 |
| `ecdhe_rsa_aes_256_gcm_sha384` | TLS 1.2, `TLS_ECDHE_RSA_WITH_AES_256_GCM_SHA384`: the same with AES-256-GCM and SHA-384 |
| `ecdhe_rsa_chacha20_poly1305_sha256` | TLS 1.2, `TLS_ECDHE_RSA_WITH_CHACHA20_POLY1305_SHA256` (RFC 7905): an RSA certificate, ChaCha20-Poly1305, SHA-256 |
| `ecdhe_ecdsa_chacha20_poly1305_sha256` | TLS 1.2, `TLS_ECDHE_ECDSA_WITH_CHACHA20_POLY1305_SHA256` (RFC 7905): an ECDSA or Ed25519 certificate, ChaCha20-Poly1305, SHA-256 |

## Example

The server's preference decides among the suites both have:

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>
#include <sgcl/net.h>
#include <sgcl/net/tls.h>

using namespace sgcl;

int main() {
    net::tls::config server_cfg;
    server_cfg.identities = {
        net::tls::identity(io::read_text("tests/net/tls_testdata/ecdsa.pem"),
                           crypto::read_secret("tests/net/tls_testdata/ecdsa.key"))};
    server_cfg.ciphers = {net::tls::cipher::aes_256_gcm_sha384,
                          net::tls::cipher::aes_128_gcm_sha256};
    net::listener incoming = net::tls::listen("127.0.0.1:0", server_cfg);

    net::tls::config cfg;
    cfg.roots = crypto::x509::certificate_pool::from_pem(
        io::read_text("tests/net/tls_testdata/ca.pem"));
    auto c = net::tls::connect(incoming.local_endpoint().to_string(), cfg);
    println("{}", net::tls::state_of(*c)->cipher == net::tls::cipher::aes_256_gcm_sha384);
    if (auto done = c->close(); !done) println("{}", done.error().message());
    if (auto done = incoming.close(); !done) println("{}", done.error().message());
}
```

Output:

```text
true
```

## See also

- [config](config.md): the lists of preference; [state](state.md): the suite settled
- [group](group.md): the key exchange groups; [version](version.md): the versions the suites belong to
- [net::tls](README.md)
