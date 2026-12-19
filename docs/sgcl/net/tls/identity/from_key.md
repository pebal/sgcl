[sgcl](../../../README.md) › [net](../../README.md) › [tls](../README.md) › [identity](README.md)

# sgcl::net::tls::identity::from_key

```cpp
static expected<identity, io::error> from_key(const crypto::x509::chain& certificates,
                                              const req::declares<crypto::family::signer> auto& key);
```

Makes an identity of a certificate chain the program has already read and a private key it holds, and returns what it
refuses as an error: Go's `tls.Certificate{Certificate: chain, PrivateKey: key}`. The chain is the leaf first. The
key is a [crypto::family::signer](../../../crypto/family/signer.md) of a kind TLS 1.3 signs `CertificateVerify` with,
a list the function closes: [Ed25519](../../../crypto/ed25519-private_key/README.md),
[Ed448](../../../crypto/ed448-private_key/README.md), ECDSA on [P-256](../../../crypto/p256-private_key/README.md),
P-384 or P-521, [RSA](../../../crypto/rsa-private_key/README.md) (with RSASSA-PSS), or a key of those kinds on a
PKCS #11 token, [crypto::pkcs11::private_key](../../../crypto/pkcs11-private_key/README.md); a key of another kind, an
ML-DSA key, an SSH key or a signer of the program's own, does not compile. The key must be the leaf's: a key of the
module is checked by a signature verified under the leaf's public key, as [from_pem](from_pem.md) checks it, a key on
a token by its public half, which must be the leaf's public key.

A key of the module is cloned into the identity's own unmanaged block, never into managed memory, and zeroed there
by [close](close.md), or before the refusal returns when the chain is empty or the key is not the leaf's;
the program's key stays the program's, to be used or dropped as it likes. A key that
is in a file is read by [from_pem](from_pem.md) instead, which needs no key object in between. A key on a token stays
on the token: the identity holds its handle, a copy of the program's, which is the same key.

## How it works

With a key on a token, `from_key` asks the token for nothing: the key is matched by its public half, so a key whose
token is removed is taken all the same. The signature schemes offered are those of a key of the module of the same
kind (for RSA, the PSS schemes the modulus holds). Every handshake that sends the certificate has the token sign:
TLS 1.3's CertificateVerify, TLS 1.2's ServerKeyExchange and a TLS 1.2 client's CertificateVerify. The token signs on
the thread that runs the handshake, so a handshake run by a task holds its worker while it signs: about a millisecond
on an HSM, 100 to 500 ms on a smart card. The token's session signs one request at a time, so concurrent handshakes
queue on its lock, each holding its worker meanwhile, and every other task queued on those workers waits with them:
peers that open connections at the token's rate (2 to 10 a second for a card) can hold every worker and stall the
whole program's runtime, not only TLS. A server that faces the internet signs with an HSM or a key of the module
for that; what would lift it is an asynchronous signing step in the handshake, which signs on the blocking pool and
gives the worker back meanwhile (a later package). An error of the token, or an RSA signature that does not verify
under the key's own public key, ends that handshake with the alert internal_error: the peer reads it as a remote internal_error, the side whose token failed as its own; the next
handshake asks the token again.

## Parameters

| Parameter | Description |
|---|---|
| `certificates` | the chain, the leaf first ([crypto::x509::chain](../../../crypto/x509.md)) |
| `key` | the leaf's private key: a key of the module, cloned, or a key on a token, its handle held |

## Return value

The identity. Or the [io::error](../../../io/error/README.md), its operation `identity`: `crypto::errc::malformed` for
an empty chain and for a key that is not the leaf's (a token's: a public half that is not the leaf's public key; an
RSA key whose signature does not verify under its own public key, as the check finds no match).

## Complexity

Linear in the size of the chain, and one signature by the key verified under the leaf's public key; for a key on a
token, a comparison of the public keys, no call to the token.

## Exceptions

`logic_error` when a key of the module was moved from, as every operation on such a key.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>
#include <sgcl/net/tls.h>

using namespace sgcl;

// A kind of key from_key takes
template<class K>
concept tls_key = requires(const crypto::x509::chain& c, const K& k) {
    net::tls::identity::from_key(c, k);
};

int main() {
    auto leaf =
        crypto::x509::certificate::from_pem(io::read_text("tests/net/tls_testdata/ed448.pem"));
    auto key = crypto::ed448::private_key::from_pem(
        crypto::read_secret("tests/net/tls_testdata/ed448.key"));
    auto made = net::tls::identity::from_key(crypto::x509::chain{*leaf}, *key);
    println("{}", made.has_value());

    auto other = crypto::ed448::private_key::generate();
    println("{}",
            net::tls::identity::from_key(crypto::x509::chain{*leaf}, other).error().message());
    println("{}", net::tls::identity::from_key(crypto::x509::chain(), *key).error().message());

    println("{} {}", tls_key<crypto::p521::private_key>, tls_key<crypto::rsa::private_key>);
    println("{} {}", tls_key<crypto::mldsa65::private_key>, tls_key<crypto::x25519::private_key>);
}
```

Output:

```text
true
identity the private key is not the leaf certificate's: malformed data
identity no certificate in the chain: malformed data
true true
false false
```

A key on a token, in a certificate the token signs itself:

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>
#include <sgcl/net/tls.h>

using namespace sgcl;

int main() {
    crypto::pkcs11::module hsm("/usr/local/lib/softhsm/libsofthsm2.so");
    auto session = hsm.open("signing", true);
    session->login(crypto::secret_text("1234").as_span());
    auto key = session->generate(crypto::x509::key_kind::p256, {.label = "tls"});

    crypto::x509::certificate_template t;
    t.dns_names = {"key.test"};
    auto leaf = crypto::x509::create_certificate(t, *key).value();
    println("{}", net::tls::identity::from_key(crypto::x509::chain{leaf}, *key).has_value());

    auto other = session->generate(crypto::x509::key_kind::p256, {.label = "other"});
    println("{}",
            net::tls::identity::from_key(crypto::x509::chain{leaf}, *other).error().message());
}
```

Output:

```text
true
identity the private key is not the leaf certificate's: malformed data
```

## See also

- [from_pem](from_pem.md): the chain and the key in PEM
- [crypto::family::signer](../../../crypto/family/signer.md): the keys that sign
- [crypto::pkcs11::private_key](../../../crypto/pkcs11-private_key/README.md): a key on a token
- [crypto::x509](../../../crypto/x509.md): the certificates
- [sgcl::net::tls::identity](README.md)
