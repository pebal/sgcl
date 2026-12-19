[sgcl](../../README.md) › [crypto](../README.md) › [x448](../x448.md)

# sgcl::crypto::x448::public_key

```cpp
#include <sgcl/crypto/x448.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::x448 {
    class public_key {
    public:
        using families = sgcl::families<family::public_key>;
    };
}
```

`sgcl::crypto::x448::public_key` is a peer's X448 key: the u coordinate of a point of Curve448, 56 bytes, what one
side of a key exchange sends the other. Any 56 bytes are one (RFC 7748 §5): a value of p or more is taken reduced,
as the RFC has it. It is made from its bytes by [from_bytes](from_bytes.md), from a SubjectPublicKeyInfo by
[from_pkix_der](from_pkix_der.md), or taken from a private key's [public_key](../x448-private_key/public_key.md);
there is no public constructor but the copy.

**The implementation has not been through an independent cryptographic audit.**

## Rules

- A plain value of 56 bytes: trivially copyable, copied and assigned freely, it lives anywhere. A public key is not
  a secret.

## Member functions

#### Conversions

| Function | Description |
|---|---|
| [from_bytes](from_bytes.md) | the key of 56 bytes (static) |
| [from_pkix_der](from_pkix_der.md) | the key of a SubjectPublicKeyInfo (static) |
| [to_pkix_der](to_pkix_der.md) | the SubjectPublicKeyInfo, 68 bytes |

#### Observers

| Function | Description |
|---|---|
| [bytes](bytes.md) | the 56 bytes |

## Non-member functions

| Function | Description |
|---|---|
| [operator==](operator_cmp.md) | compares the bytes of two keys |

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    // RFC 7748 §6.2: Bob's public key, as Alice receives it
    auto bob = crypto::x448::public_key::from_bytes(encoding::hex::decode(
        "3eb7a829b0cd20f5bcfc0b599b6feccf6da4627107bdb0d4f345b430"
        "27d8b972fc3e34fb4232a13ca706dcb57aec3dae07bdc1c67bf33609"));
    auto der = bob->to_pkix_der();
    println("{} bytes: {}", der.size(), encoding::hex::encode(der.as_slice().subslice(0, 12)));

    auto back = crypto::x448::public_key::from_pkix_der(der);
    println("{}", back == bob);
}
```

Output:

```text
68 bytes: 3042300506032b656f033900
true
```

## See also

- [x448::private_key](../x448-private_key/README.md): the key that computes the shared secret
- [family::public_key](../family/public_key.md): the public keys, and a function over any of them
- [sgcl::crypto::x448](../x448.md)
