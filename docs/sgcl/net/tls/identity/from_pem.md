[sgcl](../../../README.md) › [net](../../README.md) › [tls](../README.md) › [identity](README.md)

# sgcl::net::tls::identity::from_pem

```cpp
static expected<identity, io::error> from_pem(string_view certificate_chain_pem,      // (1)
                                              span<const byte> key_pem) noexcept;
static expected<identity, io::error> from_pem(string_view certificate_chain_pem,      // (2)
                                              span<const byte> key_pem,
                                              span<const byte> password) noexcept;
```

Makes an identity of a certificate chain and its private key, each in PEM, and returns what it refuses as an error:
Go's `tls.X509KeyPair`. The chain is every `CERTIFICATE` block of the first text, the leaf first; blocks of other
labels are passed over. The key is the first private key block of the second: `PRIVATE KEY` (PKCS #8: Ed25519, Ed448,
ECDSA P-256, P-384 or P-521, RSA), `EC PRIVATE KEY` (SEC 1: P-256, P-384 or P-521) or `RSA PRIVATE KEY` (PKCS #1). Text around
it and blocks of other labels are passed over, and it has to be a key TLS 1.3 signs with. An encrypted key
(`ENCRYPTED PRIVATE KEY`, or OpenSSL's traditional headers `Proc-Type` and `DEK-Info`) is refused by (1) and read by
(2) under its password (nginx's `ssl_password_file`), decrypted as
[crypto::pkcs8::decrypt](../../../crypto/pkcs8-decrypt.md) decrypts it; (2) reads a key that is not encrypted as (1)
does. A key that
is not the leaf's, checked by a signature verified under the leaf's public key, is refused.

The chain's text is read where it lies, during the call, and only the certificates read from it are kept. The key's
PEM is read where it lies too, and nothing of it is kept: its DER goes straight into a
[secret_bytes](../../../crypto/secret_bytes/README.md), then into the key's unmanaged block. Given the bytes of
[crypto::read_secret](../../../crypto/secret/README.md), the key never passes through managed memory; a key held as
text passes as its `as_span()`, and a `string`'s bytes are managed, which is the caller's choice.

## Parameters

| Parameter | Description |
|---|---|
| `certificate_chain_pem` | the chain in PEM, the leaf first, read where it lies during the call, the text not kept (the certificates read from it are): a `string`, a `string_slice`, a `std::string`, a literal or C text; a text built per call through its `as_string()` |
| `key_pem` | the leaf's private key in PEM |
| `password` | (2) the key's password, its bytes as given |

## Return value

The identity. Or the [io::error](../../../io/error/README.md), its operation `identity`:

- `crypto::errc::malformed` for a chain that is not PEM, a certificate that does not parse, no certificate, no
  private key block; in (1), and in (2) over a key that is not encrypted, for a key of a kind TLS 1.3 does not
  sign with and a key that is not the leaf's (an RSA key whose signature does not verify under its own public key
  among them);
- `crypto::errc::authentication` for an encrypted key given to (1); in (2) over an encrypted key, the one message
  "the key does not decrypt (a wrong password?)" for a wrong password and for every refusal after the decryption:
  bytes that do not read as a key, a key of a kind TLS 1.3 does not sign with, a key that is not the leaf's;
- `crypto::errc::unsupported` (2) for an encryption the module does not read (RC4), named.

## Complexity

Linear in the size of the PEM, and one signature by the key verified under the leaf's public key.

## Exceptions

None.

## Notes

No MAC authenticates the key's encryption in (2): a wrong password whose padding reads by chance (about one in
256) and a ciphertext altered in its last blocks, which keeps the padding and the DER structure, both give bytes
that decrypt. An answer that told them from a padding that does not read would be a padding oracle, so every
refusal after the decryption is the answer of a wrong password. The cost: under the right password, a key of
another kind, or another certificate's key, reads as a wrong password; (1), over the same key unencrypted, names
what it is.

The one answer still leaves the time: a padding that does not read returns before the plaintext is checked, while
one that reads goes on to the check of the SEQUENCE, the key's reader and, for a key that reads, the match against the
leaf, a signature by the key and its verification (the reader and the match together about 50 µs for Ed25519, 70 µs for P-256, 280 µs for P-384, 440 µs
for P-521, 1.1 ms for RSA-2048 and 6.3 ms for RSA-4096), beside about 150 µs of PBKDF2 at OpenSSL's default of 2048
iterations (the library writes its PKCS #8 with 600 000 by default, [pkcs8](../../../crypto/pkcs8.md)) and next to
nothing for OpenSSL's traditional form, whose key is one round of MD5; this is accepted while each query costs the
file's derivation and the work after the padding stays small beside it, it stops holding for a program that lets an
outsider submit altered files and time many answers, or for a cheap derivation (the traditional form, a low count),
and at 2048 iterations it does not hold for a key of P-384, P-521 or RSA, whose reader and match take longer than the
derivation: a time that did not tell them apart would cost every successful decryption constant work after it, and
such a program limits the rate of its attempts or pads the time of the answer itself.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>
#include <sgcl/net/tls.h>

using namespace sgcl;

int main() {
    string leaf_pem = io::read_text("tests/net/tls_testdata/rsa.pem");
    auto made = net::tls::identity::from_pem(leaf_pem,
                                             crypto::read_secret("tests/net/tls_testdata/rsa.key"));
    println("{}", made.has_value());

    auto mismatched = net::tls::identity::from_pem(
        leaf_pem, crypto::read_secret("tests/net/tls_testdata/ecdsa.key"));
    println("{}", mismatched.error().message());

    auto bare = net::tls::identity::from_pem("no certificate here",
                                             crypto::read_secret("tests/net/tls_testdata/rsa.key"));
    println("{}", bare.error().code() == crypto::errc::malformed);

    string encrypted = "-----BEGIN ENCRYPTED PRIVATE KEY-----\n"
                       "MIIBvTBXBgkqhkiG9w0BBQ0w\n"
                       "-----END ENCRYPTED PRIVATE KEY-----\n";
    auto locked = net::tls::identity::from_pem(leaf_pem, encrypted.as_span());
    println("{}", locked.error().code() == crypto::errc::authentication);
}
```

Output:

```text
true
identity the private key is not the leaf certificate's: malformed data
true
true
```

## See also

- [(constructor)](identity.md): the same, an error thrown
- [certificates](certificates.md): the chain read
- [crypto::x509](../../../crypto/x509.md): the certificates
- [sgcl::net::tls::identity](README.md)
