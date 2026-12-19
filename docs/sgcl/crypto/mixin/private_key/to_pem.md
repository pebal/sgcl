[sgcl](../../../README.md) › [crypto](../../README.md) › [mixin](../README.md) › [private_key](README.md)

# sgcl::crypto::mixin::private_key\<D\>::to_pem

```cpp
template<class K = D>
secret_text to_pem() const;                                                 // (1)
template<class K = D>
string to_pem(span<const byte> password) const;                             // (2)
template<class K = D>
string to_pem(span<const byte> password, const pkcs8::options& o) const;    // (3)
```

1. Returns the key as PEM: a `PRIVATE KEY` block over the class's PKCS #8 (`to_pkcs8_der()`), the base64 in lines of
   64 characters and `"\n"` after each line, byte for byte as Go's `pem.Encode` of `x509.MarshalPKCS8PrivateKey` and
   OpenSSL's `genpkey` write it. It is a secret that is text, so it is written straight into storage of the exact size
   and handed back as a [secret_text](../../secret_text/README.md), never into managed memory: the program reads it
   where it uses it, `as_string_view()` for a function that reads text, `as_span()` for one that reads bytes (a file's
   write), and hands its storage on without a copy with `into_bytes()` where a `secret_bytes` is asked for (a field of
   [net::dkim::signer::fields](../../../net/dkim/signer-fields.md)).
2. Seals the key under the password: an `ENCRYPTED PRIVATE KEY` block (lines of 64 characters) over the
   EncryptedPrivateKeyInfo of [pkcs8::encrypt](../../pkcs8-encrypt.md) with [pkcs8::options](../../pkcs8-options.md)'
   defaults — PBES2 with PBKDF2-HMAC-SHA-256 of 600 000 iterations, AES-256-CBC, a random salt and IV — which
   OpenSSL, Java and .NET read. The result is ciphertext, no secret, so a `string`.
3. The same with the writer's fields of `o`: `iterations`, or scrypt of `o.scrypt` (`o.kdf`), which OpenSSL and
   Python read.

The forms are there for every key with a PKCS #8 form ([the mixin](README.md#rules)), not for ML-DSA, SLH-DSA and
HPKE. Each is a template whose one parameter, `K`, is the class itself, its default, and must be it: a form of the
class's own, never of another key. Every key writes `PRIVATE KEY`, also an ECDSA key read from `EC PRIVATE KEY` and
an RSA key read from `RSA PRIVATE KEY`.

## Parameters

| Parameter | Description |
|---|---|
| `password` | (2–3) the password, its bytes as given (a text through `as_span()`) |
| `o` | (3) the writer's fields of [pkcs8::options](../../pkcs8-options.md): `kdf`, `iterations`, `scrypt` |

## Return value

- (1) The PEM text: 119 bytes for an Ed25519 or X25519 key, 156 for an Ed448 key, lines of 64 characters between
  the `BEGIN` and `END` lines.
- (2–3) The PEM text of the `ENCRYPTED PRIVATE KEY` block.

## Complexity

- (1) Linear in the size of the key's PKCS #8: constant for the elliptic curves' keys.
- (2–3) The same, and the key derivation: PBKDF2-HMAC-SHA-256's iterations (about 0.2 s at the default 600 000 on
  a 2024 machine), or scrypt's `o.scrypt` (32 MiB and about 0.1 s at its defaults).

## Exceptions

- `logic_error` when the key was moved from.
- (3) `invalid_argument` for `o.iterations` of 0 or scrypt costs out of range.

## Notes

`pkcs8::options` is only declared by the keys' own headers: a program that calls (3) includes `sgcl/crypto/pkcs8.h`,
which `sgcl/crypto.h` does.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    // the published key of RFC 6979, A.2.5; a key of a program's own is never printed
    auto key = crypto::p256::private_key::from_bytes(encoding::hex::decode(
        "c9afa9d845ba75166b5c215767b1d6934e50c3db36e89b127b8a622b120f6721"));
    io::stdout.write(key->to_pem().as_span());

    // the Ed25519 key of the tree's TLS tests, written back as it was read
    crypto::secret_bytes file = crypto::read_secret("tests/net/tls_testdata/ed25519.key");
    crypto::secret_bytes pem = crypto::ed25519::private_key::from_pem(file)->to_pem().into_bytes();
    println("{} {}", pem.size(), pem == file);
}
```

Output:

```text
-----BEGIN PRIVATE KEY-----
MIGHAgEAMBMGByqGSM49AgEGCCqGSM49AwEHBG0wawIBAQQgya+p2EW6dRZrXCFX
Z7HWk05Qw9s26JsSe4piKxIPZyGhRANCAARg/tS6JVqdMclh63TGNW1owEm4kjth
+mzmaWIuYPKftnkD/hAIuLyZpBrp6VYovGTy8bIMLX6fUXejwpTURiKZ
-----END PRIVATE KEY-----
119 true
```

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto key = crypto::ed448::private_key::generate();
    // sealed with scrypt instead of PBKDF2, the costs left at their defaults
    const crypto::secret_text password = "correct horse";
    string pem = key.to_pem(password.as_span(), {.kdf = crypto::pkcs8::kdf::scrypt});
    println("{}", pem.starts_with("-----BEGIN ENCRYPTED PRIVATE KEY-----"));
    println("{}",
            crypto::ed448::private_key::from_pem(pem.as_span(), password.as_span()).has_value());
}
```

Output:

```text
true
true
```

## See also

- [from_pem](from_pem.md): the reverse
- [to_pkcs8_der](to_pkcs8_der.md): the EncryptedPrivateKeyInfo alone
- [pkcs8::encrypt](../../pkcs8-encrypt.md): any PrivateKeyInfo sealed
- [sgcl::crypto::mixin::private_key\<D\>](README.md)
