[sgcl](../../README.md) › [crypto](../README.md) › [ed448](../ed448.md)

# sgcl::crypto::ed448::public_key

```cpp
#include <sgcl/crypto/ed448.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::ed448 {
    class public_key {
    public:
        using families = sgcl::families<family::public_key, family::verifier>;
    };
}
```

`sgcl::crypto::ed448::public_key` is an Ed448 key that verifies: a point of the curve as its 57 bytes, checked to be
the canonical encoding of a point when the key is made and decoded again at each verification. It is made from its
bytes by [from_bytes](from_bytes.md), which takes only the canonical encoding of a point (RFC 8032 §5.2.3), from a
SubjectPublicKeyInfo by [from_pkix_der](from_pkix_der.md), or taken from a private key's
[public_key](../ed448-private_key/public_key.md); there is no public constructor but the copy. It verifies pure Ed448
signatures with [verify](verify.md) and Ed448ph ones with [verify_prehashed](verify_prehashed.md).

**The implementation has not been through an independent cryptographic audit.**

## Rules

- A plain value of 57 bytes: trivially copyable, copied and assigned freely, it lives anywhere. A public key is not
  a secret.

## Member functions

#### Conversions

| Function | Description |
|---|---|
| [from_bytes](from_bytes.md) | the key of 57 bytes, a canonical point (static) |
| [from_pkix_der](from_pkix_der.md) | the key of a SubjectPublicKeyInfo (static) |
| [to_pkix_der](to_pkix_der.md) | the SubjectPublicKeyInfo, 69 bytes |

#### Observers

| Function | Description |
|---|---|
| [bytes](bytes.md) | the 57 bytes |

#### Signatures

| Function | Description |
|---|---|
| [verify](verify.md) | checks whether a signature is this key's Ed448 signature of a message |
| [verify_prehashed](verify_prehashed.md) | checks whether a signature is this key's Ed448ph signature of a message |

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
    // RFC 8032 §7.4's "Blank": the public key, the empty message and its signature
    auto key = crypto::ed448::public_key::from_bytes(encoding::hex::decode(
        "5fd7449b59b461fd2ce787ec616ad46a1da1342485a70e1f8a0ea75d80"
        "e96778edf124769b46c7061bd6783df1e50f6cd1fa1abeafe8256180"));
    auto signature = encoding::hex::decode(
        "533a37f6bbe457251f023c0d88f976ae2dfb504a843e34d2074fd823d4"
        "1a591f2b233f034f628281f2fd7a22ddd47d7828c59bd0a21bfd3980ff"
        "0d2028d4b18a9df63e006c5d1c2d345b925d8dc00b4104852db99ac5c7"
        "cdda8530a113a0f4dbb61149f05a7363268c71d95808ff2e652600");
    println("{}", key->verify({}, signature));
    println("{}", key->verify(string("a").as_span(), signature));
    println("{} bytes", key->to_pkix_der().size());
}
```

Output:

```text
true
false
69 bytes
```

## See also

- [ed448::private_key](../ed448-private_key/README.md): the key that signs
- [family::public_key](../family/public_key.md): the public keys, and a function over any of them
- [family::verifier](../family/verifier.md): the keys that verify, and a function over any of them
- [sgcl::crypto::ed448](../ed448.md)
