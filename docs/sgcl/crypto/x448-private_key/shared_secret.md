[sgcl](../../README.md) › [crypto](../README.md) › [x448](../x448.md) › [private_key](README.md)

# sgcl::crypto::x448::private_key::shared_secret

```cpp
expected<secret<56>, error> shared_secret(const x448::public_key& peer) const;
```

Computes the secret shared with the owner of `peer`, X448(private, peer) of RFC 7748 §5: the Montgomery ladder over
the 448 bits of the clamped scalar, which takes the same steps whatever the bits, its points swapped by masks, never
by a branch. A peer's key of small order makes the result all zeros whatever the private key; it is refused (RFC 7748
§6.2), as OpenSSL refuses it, found with no branch on the secret bytes.

The secret is not a key: it goes through a key derivation, [hkdf](../hkdf/README.md) with a label of the protocol, and
what comes out is the key of a cipher or a MAC, as TLS 1.3 and HPKE do.

## Parameters

| Parameter | Description |
|---|---|
| `peer` | the other side's public key |

## Return value

The secret, a [secret\<56\>](../secret/README.md), or an [error](../error/README.md) `errc::invalid_key` when it would be
all zeros.

## Complexity

Constant: one ladder of 448 steps and one inversion.

## Exceptions

`logic_error` when the key was moved from.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    // RFC 7748 §5.2's first X448 vector: a scalar, a u coordinate and their product
    auto key = crypto::x448::private_key::from_bytes(encoding::hex::decode(
        "3d262fddf9ec8e88495266fea19a34d28882acef045104d0d1aae121"
        "700a779c984c24f8cdd78fbff44943eba368f54b29259a4f1c600ad3"));
    auto peer = crypto::x448::public_key::from_bytes(encoding::hex::decode(
        "06fce640fa3487bfda5f6cf2d5263f8aad88334cbd07437f020f08f9"
        "814dc031ddbdc38c19c6da2583fa5429db94ada18aa7a7fb4ef8a086"));
    auto published = encoding::hex::decode(
        "ce3e4ff95a60dc6697da1db1d85e6afbdf79b50a2412d7546d5f239f"
        "e14fbaadeb445fc66a01b0779d98223961111e21766282f73dd96b6f");

    auto shared = key->shared_secret(peer);
    println("{}", crypto::constant_time::equal(shared, published));

    // a key of small order: the all-zero one
    auto zero = crypto::x448::public_key::from_bytes(array<byte, 56>{});
    println("{}", key->shared_secret(zero).error().message());
}
```

Output:

```text
true
the shared secret is zero: the peer's key is of small order
```

## See also

- [public_key](public_key.md): what the peer is sent
- [hkdf](../hkdf/README.md): what the secret goes through
- [sgcl::crypto::x448::private_key](README.md)
