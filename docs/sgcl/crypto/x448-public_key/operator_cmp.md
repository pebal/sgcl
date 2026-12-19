[sgcl](../../README.md) › [crypto](../README.md) › [x448](../x448.md) › [public_key](README.md)

# sgcl::crypto::x448::operator== (sgcl::crypto::x448::public_key)

```cpp
friend bool operator==(const public_key& a, const public_key& b) noexcept;
```

Compares the bytes of two keys. A public key is not a secret, so the comparison is an ordinary one, which may stop at
the first byte that differs. The bytes are compared as given: a u of p or more and its reduced value are the same
point and not equal keys. `!=` is made from it by the compiler.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the keys compared |

## Return value

Whether the keys are the same 56 bytes.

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
    // RFC 7748 §6.2's key of Bob: computed from the private key, and as Alice received it
    auto bob = crypto::x448::private_key::from_bytes(encoding::hex::decode(
        "1c306a7ac2a0e2e0990b294470cba339e6453772b075811d8fad0d1d"
        "6927c120bb5ee8972b0d3e21374c9c921b09d1b0366f10b65173992d"));
    auto received = crypto::x448::public_key::from_bytes(encoding::hex::decode(
        "3eb7a829b0cd20f5bcfc0b599b6feccf6da4627107bdb0d4f345b430"
        "27d8b972fc3e34fb4232a13ca706dcb57aec3dae07bdc1c67bf33609"));
    println("{}", received.value() == bob->public_key());
}
```

Output:

```text
true
```

## See also

- [bytes](bytes.md): the bytes compared
- [sgcl::crypto::x448::public_key](README.md)
