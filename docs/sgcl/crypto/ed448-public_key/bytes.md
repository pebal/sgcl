[sgcl](../../README.md) › [crypto](../README.md) › [ed448](../ed448.md) › [public_key](README.md)

# sgcl::crypto::ed448::public_key::bytes

```cpp
const array<byte, 57>& bytes() const noexcept;
```

Returns the 57 bytes of the key, the encoding of its point as RFC 8032 §5.2.2 writes it: y little-endian in 56 bytes,
then a byte whose top bit is the sign of x and whose other bits are zero. They are what [from_bytes](from_bytes.md)
takes back and what a peer is given.

## Parameters

None.

## Return value

A reference to the key's bytes, valid while the key lives.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    // RFC 8032 §7.5's "TEST abc" seed and the public key it gives
    auto key = crypto::ed448::private_key::from_seed(encoding::hex::decode(
        "833fe62409237b9d62ec77587520911e9a759cec1d19755b7da901b96d"
        "ca3d42ef7822e0d5104127dc05d6dbefde69e3ab2cec7c867c6e2c49"));
    println("{}", encoding::hex::encode(key->public_key().bytes()));
}
```

Output:

```text
259b71c19f83ef77a7abd26524cbdb3161b590a48f7d17de3ee0ba9c52beb743c09428a131d6b1b57303d90d8132c276d5ed3d5d01c0f53880
```

## See also

- [from_bytes](from_bytes.md): the reverse
- [to_pkix_der](to_pkix_der.md): the key in a SubjectPublicKeyInfo
- [sgcl::crypto::ed448::public_key](README.md)
