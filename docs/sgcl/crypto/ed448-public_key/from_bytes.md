[sgcl](../../README.md) › [crypto](../README.md) › [ed448](../ed448.md) › [public_key](README.md)

# sgcl::crypto::ed448::public_key::from_bytes

```cpp
static expected<public_key, error> from_bytes(span<const byte> bytes) noexcept;
```

Makes the key of 57 bytes, the canonical encoding of a point on the curve, as RFC 8032 §5.2.3 decodes it. An encoding
of y = p or more, one with any of the seven unused bits of the last byte set, and an x of 0 with the sign bit set (the
"negative zero") are not points by the RFC and are refused, as is a y for which there is no x. The identity and the
points of small order are taken, as the RFC takes them; the cofactored equation of
[verify](verify.md) leaves them nothing to forge with.

## Parameters

| Parameter | Description |
|---|---|
| `bytes` | the 57 bytes of the key |

## Return value

The key, or an [error](../error/README.md) `errc::invalid_key` when `bytes` is not 57 bytes long or not the encoding of a
point of the curve.

## Complexity

Constant: one decompression, a square root in the field.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    // RFC 8032 §7.4's "Blank" key
    vector<byte> bytes = encoding::hex::decode(
        "5fd7449b59b461fd2ce787ec616ad46a1da1342485a70e1f8a0ea75d80"
        "e96778edf124769b46c7061bd6783df1e50f6cd1fa1abeafe8256180");
    println("{}", crypto::ed448::public_key::from_bytes(bytes).has_value());

    bytes[56] |= byte{1};  // an unused bit of the last byte
    println("{}", crypto::ed448::public_key::from_bytes(bytes).error().message());

    auto short_key = crypto::ed448::public_key::from_bytes(encoding::hex::decode("5fd7449b"));
    println("{}", short_key.error().message());
}
```

Output:

```text
true
not the encoding of a point of Ed448
an Ed448 public key is 57 bytes
```

## See also

- [from_pkix_der](from_pkix_der.md): the key of a SubjectPublicKeyInfo
- [bytes](bytes.md): the reverse
- [sgcl::crypto::ed448::public_key](README.md)
