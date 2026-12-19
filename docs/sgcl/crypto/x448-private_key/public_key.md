[sgcl](../../README.md) › [crypto](../README.md) › [x448](../x448.md) › [private_key](README.md)

# sgcl::crypto::x448::private_key::public_key

```cpp
x448::public_key public_key() const;
```

Returns the public key, what the peer is sent. It was computed when the key was made, X448(k, 5) of RFC 7748 by
Ed448's constant-time fixed-base multiplication and the map to the Montgomery curve; this is a copy.

## Parameters

None.

## Return value

The [public key](../x448-public_key/README.md).

## Complexity

Constant.

## Exceptions

`logic_error` when the key was moved from.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    // RFC 7748 §6.2's private key of Bob and the public key it gives
    auto bob = crypto::x448::private_key::from_bytes(encoding::hex::decode(
        "1c306a7ac2a0e2e0990b294470cba339e6453772b075811d8fad0d1d"
        "6927c120bb5ee8972b0d3e21374c9c921b09d1b0366f10b65173992d"));
    crypto::x448::public_key published = bob->public_key();
    println("{}", encoding::hex::encode(published.bytes()));
}
```

Output:

```text
3eb7a829b0cd20f5bcfc0b599b6feccf6da4627107bdb0d4f345b43027d8b972fc3e34fb4232a13ca706dcb57aec3dae07bdc1c67bf33609
```

## See also

- [shared_secret](shared_secret.md): what the peer computes with it
- [x448::public_key](../x448-public_key/README.md)
- [sgcl::crypto::x448::private_key](README.md)
