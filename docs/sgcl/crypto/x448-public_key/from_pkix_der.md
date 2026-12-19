[sgcl](../../README.md) › [crypto](../README.md) › [x448](../x448.md) › [public_key](README.md)

# sgcl::crypto::x448::public_key::from_pkix_der

```cpp
static expected<public_key, error> from_pkix_der(span<const byte> der) noexcept;
```

Makes the key of a SubjectPublicKeyInfo (RFC 8410, OID 1.3.101.111), the DER that OpenSSL writes, and then takes its
56 bytes as [from_bytes](from_bytes.md) takes them. The reading is strict DER: the algorithm has no parameters.

## Parameters

| Parameter | Description |
|---|---|
| `der` | the DER of the SubjectPublicKeyInfo |

## Return value

The key, or an [error](../error/README.md): `errc::unsupported` for another algorithm's key, `errc::malformed` for DER that
cannot be read, with the [offset](../error/offset.md) where it was found.

## Complexity

Linear in the size of `der`.

## Exceptions

None.

## Notes

The DER of a public key is not a secret, so a PEM block of one is read by [encoding::pem](../../encoding/pem/README.md)
and its bytes given here.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    // RFC 7748 §6.2's public key of Bob in a PEM block, as OpenSSL writes it
    encoding::pem block("-----BEGIN PUBLIC KEY-----\n"
                        "MEIwBQYDK2VvAzkAPreoKbDNIPW8/AtZm2/sz22kYnEHvbDU80W0MCfYuXL8PjT7\n"
                        "QjKhPKcG3LV67D2uB73BxnvzNgk=\n"
                        "-----END PUBLIC KEY-----\n");
    auto key = crypto::x448::public_key::from_pkix_der(block.bytes());
    println("{}", encoding::hex::encode(key->bytes()));

    // an Ed448 key's SubjectPublicKeyInfo
    auto ed = crypto::ed448::private_key::generate();
    auto other = crypto::x448::public_key::from_pkix_der(ed.public_key().to_pkix_der());
    println("{}", other.error().message());
}
```

Output:

```text
3eb7a829b0cd20f5bcfc0b599b6feccf6da4627107bdb0d4f345b43027d8b972fc3e34fb4232a13ca706dcb57aec3dae07bdc1c67bf33609
offset 6: the key is of another algorithm
```

## See also

- [to_pkix_der](to_pkix_der.md): the reverse
- [from_bytes](from_bytes.md): the key of 56 bytes
- [sgcl::crypto::x448::public_key](README.md)
