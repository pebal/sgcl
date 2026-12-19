[sgcl](../../README.md) › [crypto](../README.md) › [pkcs11](../pkcs11.md) › [private_key](README.md)

# sgcl::crypto::pkcs11::private_key::decrypt_oaep

```cpp
expected<secret_bytes, error> decrypt_oaep(hash_id h, span<const byte> ciphertext) const;
```

An RSAES-OAEP ciphertext decrypted on the token (CKM_RSA_PKCS_OAEP, MGF1 of `h`, no label), into plain memory: what
an RSA public key's `encrypt_oaep` encrypts, a CMS content key.

## Parameters

| Parameter | Description |
|---|---|
| `h` | the OAEP hash |
| `ciphertext` | the ciphertext |

## Return value

The plaintext, in a [secret_bytes](../secret_bytes/README.md), or a [crypto::error](../error/README.md):
`errc::authentication` for a ciphertext that does not decrypt, `errc::unsupported` for a key that is not RSA.

## Complexity

Constant, and the token's decryption.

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
    auto key = session->generate(crypto::x509::key_kind::rsa, {.label = "signer"});
    auto ct = key->public_key().rsa().encrypt_oaep(crypto::hash_id::sha256,
                                                   string("a content key").as_span());
    auto pt = key->decrypt_oaep(crypto::hash_id::sha256, ct);
    println("{}", pt->size());
}
```

Output:

```text
13
```

## See also

- [rsa::public_key](../rsa-public_key/README.md)
- [sgcl::crypto::pkcs11::private_key](README.md)
