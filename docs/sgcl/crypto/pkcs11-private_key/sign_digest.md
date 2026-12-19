[sgcl](../../README.md) › [crypto](../README.md) › [pkcs11](../pkcs11.md) › [private_key](README.md)

# sgcl::crypto::pkcs11::private_key::sign_digest

```cpp
expected<vector<byte>, error> sign_digest(hash_id h, span<const byte> digest) const;
```

A signature of a digest the caller made, as [sign](sign.md) signs the digest it makes: RSA PKCS #1 v1.5 or ECDSA.
An Ed25519 key signs a message, not a digest.

## Parameters

| Parameter | Description |
|---|---|
| `h` | the hash the digest is of |
| `digest` | the digest, of `h`'s size |

## Return value

The signature, or a [crypto::error](../error/README.md): `errc::unsupported` for a digest of another size, an
Ed25519 key, a mechanism the token lacks.

## Complexity

Constant, and the token's signature.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    crypto::pkcs11::module hsm("/usr/local/lib/softhsm/libsofthsm2.so");
    auto session = hsm.open("signing", true);
    session->login(crypto::secret_text("1234").as_span());
    auto key = session->generate(crypto::x509::key_kind::p256, {.label = "signer"});
    auto d = crypto::sha256::of("a message");
    auto sig = key->sign_digest(crypto::hash_id::sha256, d);
    println("{}", key->public_key().p256().verify_digest(d, *sig));
}
```

Output:

```text
true
```

## See also

- [sign](sign.md)
- [sgcl::crypto::pkcs11::private_key](README.md)
