[sgcl](../../README.md) › [crypto](../README.md) › [ed448](../ed448.md) › [public_key](README.md)

# sgcl::crypto::ed448::public_key::from_pkix_der

```cpp
static expected<public_key, error> from_pkix_der(span<const byte> der) noexcept;
```

Makes the key of a SubjectPublicKeyInfo (RFC 8410, OID 1.3.101.113), the DER that OpenSSL writes, and then takes its
57 bytes as [from_bytes](from_bytes.md) takes them. The reading is strict DER: the algorithm has no parameters.

## Parameters

| Parameter | Description |
|---|---|
| `der` | the DER of the SubjectPublicKeyInfo |

## Return value

The key, or an [error](../error/README.md): `errc::unsupported` for another algorithm's key, `errc::malformed` for DER that
cannot be read, with the [offset](../error/offset.md) where it was found, and the errors of
[from_bytes](from_bytes.md).

## Complexity

Linear in the size of `der`, and one decompression.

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
    // RFC 8032 §7.4's "Blank" key in a PEM block, as OpenSSL writes it
    encoding::pem block("-----BEGIN PUBLIC KEY-----\n"
                        "MEMwBQYDK2VxAzoAX9dEm1m0Yf0s54fsYWrUah2hNCSFpw4fig6nXYDpZ3jt8SR2\n"
                        "m0bHBhvWeD3x5Q9s0foavq/oJWGA\n"
                        "-----END PUBLIC KEY-----\n");
    auto key = crypto::ed448::public_key::from_pkix_der(block.bytes());
    println("{}", encoding::hex::encode(key->bytes()));

    auto cut = crypto::ed448::public_key::from_pkix_der(block.bytes().as_slice().subslice(0, 60));
    println("{}", cut.error().message());
}
```

Output:

```text
5fd7449b59b461fd2ce787ec616ad46a1da1342485a70e1f8a0ea75d80e96778edf124769b46c7061bd6783df1e50f6cd1fa1abeafe8256180
DER: not one SEQUENCE
```

## See also

- [to_pkix_der](to_pkix_der.md): the reverse
- [from_bytes](from_bytes.md): the key of 57 bytes
- [sgcl::crypto::ed448::public_key](README.md)
