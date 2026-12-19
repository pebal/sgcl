[sgcl](../../README.md) › [crypto](../README.md) › [ed448](../ed448.md) › [private_key](README.md)

# sgcl::crypto::ed448::private_key::from_pkcs8_der

```cpp
static expected<private_key, error> from_pkcs8_der(span<const byte> der) noexcept;
```

Makes the key of a PKCS #8 PrivateKeyInfo (RFC 8410, OID 1.3.101.113), the seed inside, the DER that OpenSSL writes.
The reading is strict DER. A version 1 PKCS #8 (RFC 5958's OneAsymmetricKey) may carry the public key, which must be
the one the seed gives, and attributes, which are skipped. The seed goes from `der` into the object, its copy on the
stack zeroed; nothing of it is left in managed memory.

An EncryptedPrivateKeyInfo under a password is read by [mixin::private_key](../mixin/private_key/README.md)'s
[from_pkcs8_der](../mixin/private_key/from_pkcs8_der.md).

## Parameters

| Parameter | Description |
|---|---|
| `der` | the DER of the PrivateKeyInfo |

## Return value

The key, or an [error](../error/README.md): `errc::unsupported` for another algorithm's key, `errc::malformed` for DER that
cannot be read, with the [offset](../error/offset.md) where it was found, and `errc::invalid_key` for a public key
that is not the seed's.

## Complexity

Linear in the size of `der`, and one SHAKE256 and one fixed-base multiplication.

## Exceptions

None.

## Notes

The DER holds the seed: a program keeps it in a [secret_bytes](../secret_bytes/README.md), as
[to_pkcs8_der](to_pkcs8_der.md) gives it, and reads a file of it with [read_secret](../read_secret.md).

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    // RFC 8032 §7.4's "Blank" seed in a PKCS #8
    vector<byte> der = encoding::hex::decode(
        "3047020100300506032b6571043b0439"
        "6c82a562cb808d10d632be89c8513ebf6c929f34ddfa8c9f63c9960ef6"
        "e348a3528c8a3fcc2f044e39a3fc5b94492f8f032e7549a20098f95b");
    auto key = crypto::ed448::private_key::from_pkcs8_der(der);
    println("{}", encoding::hex::encode(key->public_key().bytes()));

    // the same DER under X448's OID, 1.3.101.111
    der[11] = byte{0x6f};
    println("{}", crypto::ed448::private_key::from_pkcs8_der(der).error().message());
}
```

Output:

```text
5fd7449b59b461fd2ce787ec616ad46a1da1342485a70e1f8a0ea75d80e96778edf124769b46c7061bd6783df1e50f6cd1fa1abeafe8256180
offset 9: the key is of another algorithm
```

## See also

- [to_pkcs8_der](to_pkcs8_der.md): the reverse
- [from_pkcs8_der](../mixin/private_key/from_pkcs8_der.md): the key of an EncryptedPrivateKeyInfo under a password
- [from_pem](../mixin/private_key/from_pem.md): the key of PEM text
- [sgcl::crypto::ed448::private_key](README.md)
