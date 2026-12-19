[sgcl](../../../README.md) › [crypto](../../README.md) › [mixin](../README.md) › [private_key](README.md)

# sgcl::crypto::mixin::private_key\<D\>::to_pkcs8_der

```cpp
template<class K = D>
vector<byte> to_pkcs8_der(span<const byte> password) const;                             // (1)
template<class K = D>
vector<byte> to_pkcs8_der(span<const byte> password, const pkcs8::options& o) const;    // (2)
```

Seals the key under the password: the EncryptedPrivateKeyInfo (DER) of [pkcs8::encrypt](../../pkcs8-encrypt.md) over
the class's own PKCS #8 (`to_pkcs8_der()`, [ed25519](../../ed25519-private_key/to_pkcs8_der.md),
[p256](../../p256-private_key/to_pkcs8_der.md), [rsa](../../rsa-private_key/to_pkcs8_der.md), …), which these forms
stand beside. The result is ciphertext, so a `vector<byte>`; what is sealed passes only through a
[secret_bytes](../../secret_bytes/README.md).

1. With [pkcs8::options](../../pkcs8-options.md)' defaults: PBES2 with PBKDF2-HMAC-SHA-256 of 600 000 iterations,
   AES-256-CBC, a random salt and IV, which OpenSSL, Java and .NET read.
2. With the writer's fields of `o`: `iterations`, or scrypt of `o.scrypt` (`o.kdf`), which OpenSSL and Python read.

The forms are there for every key with a PKCS #8 form ([the mixin](README.md#rules)), not for ML-DSA, SLH-DSA and
HPKE. Each is a template whose one parameter, `K`, is the class itself, its default, and must be it: a
form of the class's own, never of another key.

## Parameters

| Parameter | Description |
|---|---|
| `password` | the password, its bytes as given (a text through `as_span()`) |
| `o` | (2) the writer's fields of [pkcs8::options](../../pkcs8-options.md): `kdf`, `iterations`, `scrypt` |

## Return value

The DER of the EncryptedPrivateKeyInfo.

## Complexity

The key derivation: PBKDF2-HMAC-SHA-256's iterations (about 0.2 s at the default 600 000 on a 2024 machine), or
scrypt's `o.scrypt` (32 MiB and about 0.1 s at its defaults); then linear in the size of the key's PKCS #8.

## Exceptions

- `logic_error` when the key was moved from.
- (2) `invalid_argument` for `o.iterations` of 0 or scrypt costs out of range.

## Notes

`pkcs8::options` is only declared by the keys' own headers: a program that calls (2) includes `sgcl/crypto/pkcs8.h`,
which `sgcl/crypto.h` does.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto key = crypto::x25519::private_key::generate();
    // sealed with a low count for the example; the default is 600 000
    const crypto::secret_text password = "pw";
    vector<byte> der = key.to_pkcs8_der(password.as_span(), {.iterations = 1000});
    auto info = crypto::pkcs8::decrypt(der, password.as_span());
    println("{}", *info == key.to_pkcs8_der());
}
```

Output:

```text
true
```

## See also

- [from_pkcs8_der](from_pkcs8_der.md): the reverse
- [to_pem](to_pem.md): the same in PEM, an `ENCRYPTED PRIVATE KEY` block
- [pkcs8::encrypt](../../pkcs8-encrypt.md): any PrivateKeyInfo sealed
- [sgcl::crypto::mixin::private_key\<D\>](README.md)
