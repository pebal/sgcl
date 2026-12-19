[sgcl](../README.md) › [crypto](README.md) › [pkcs8](pkcs8.md)

# sgcl::crypto::pkcs8::encrypt

```cpp
vector<byte> encrypt(span<const byte> private_key_info, span<const byte> password,
                     const options& o = {});
```

The EncryptedPrivateKeyInfo (RFC 5958 §3, DER) of a PrivateKeyInfo under a password: PBES2 (RFC 8018 §6.2) with the
derivation of `o.kdf` — PBKDF2-HMAC-SHA-256 of `o.iterations`, or scrypt of `o.scrypt` — and AES-256-CBC, a random
16-byte salt and IV. OpenSSL, Java and .NET read it (scrypt: OpenSSL and Python). The key types call it from their
`to_pem(password)` and `to_pkcs8_der(password)`; it takes any PrivateKeyInfo, of a key the module has no type for too.

## How it works

The key is derived once (PBKDF2's `o.iterations` HMACs, or scrypt's `128 r N` bytes of memory and its work) into
plain memory, the PrivateKeyInfo encrypted where it lies into the ciphertext, the structure written around it: no
copy of the PrivateKeyInfo is made, and the derived key is zeroed when it goes. The cost is the derivation's, chosen
by `o`; the rest is linear in the key's size.

## Parameters

| Parameter | Description |
|---|---|
| `private_key_info` | the PrivateKeyInfo (PKCS #8, DER): a key type's `to_pkcs8_der()` |
| `password` | the password, its bytes as given (UTF-8 as OpenSSL takes it; a text through `as_span()`) |
| `o` | the writer's fields: `kdf`, `iterations`, `scrypt` ([options](pkcs8-options.md)) |

## Return value

The DER of the EncryptedPrivateKeyInfo: ciphertext, so a `vector<byte>`.

## Complexity

The derivation (`o.iterations` of HMAC-SHA-256, or scrypt's `o.scrypt`), and linear in the size of the key.

## Exceptions

`std::invalid_argument` for `o.iterations` of 0 with PBKDF2, or scrypt costs out of range (a cost that is not a power
of two above 1, or 128 r N p past what scrypt computes).

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto key = crypto::x25519::private_key::generate();
    const crypto::secret_text password = "pw";
    auto der = crypto::pkcs8::encrypt(key.to_pkcs8_der(), password.as_span(), {.iterations = 1000});
    auto info = crypto::pkcs8::decrypt(der, password.as_span());
    println("{}", *info == key.to_pkcs8_der());
}
```

Output:

```text
true
```

## See also

- [decrypt](pkcs8-decrypt.md)
- [mixin::private_key::to_pem](mixin/private_key/to_pem.md): a key type's sealed PEM
- [sgcl::crypto::pkcs8](pkcs8.md)
