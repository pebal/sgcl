[sgcl](../../README.md) › [crypto](../README.md) › [x448](../x448.md) › [private_key](README.md)

# sgcl::crypto::x448::private_key::operator=

```cpp
private_key& operator=(private_key&& other) noexcept;    // (1)
private_key& operator=(const private_key&) = delete;     // (2)
```

1. Takes the key of `other` over, in place of this key, and zeroes it in `other` with stores the compiler cannot
   drop. A key moved from becomes a key again by this assignment. Assigned to itself, a key is left as it is.
2. A key is not copied by an assignment: a second one is asked for by name, with [clone](clone.md).

## Parameters

| Parameter | Description |
|---|---|
| `other` | the key taken over |

## Return value

`*this`.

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
    // RFC 7748 §6.2's key of Alice, in place of a generated one
    auto key = crypto::x448::private_key::generate();
    auto alice = crypto::x448::private_key::from_bytes(encoding::hex::decode(
        "9a8f4925d1519f5775cf46b04b5800d4ee9ee8bae8bc5565d498c28d"
        "d9c9baf574a9419744897391006382a6f127ab1d9ac2d8c0a598726b"));
    key = std::move(alice.value());
    println("{}", encoding::hex::encode(key.public_key().bytes()));
}
```

Output:

```text
9b08f7cc31b7e3e67d22d5aea121074a273bd2b83de09c63faa73d2c22c5d9bbc836647241d953d40c5b12da88120d53177f80e532c41fa0
```

## See also

- [(constructor)](x448-private_key.md): the same for a construction
- [sgcl::crypto::x448::private_key](README.md)
