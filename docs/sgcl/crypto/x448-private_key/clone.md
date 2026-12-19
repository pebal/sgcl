[sgcl](../../README.md) › [crypto](../README.md) › [x448](../x448.md) › [private_key](README.md)

# sgcl::crypto::x448::private_key::clone

```cpp
private_key clone() const;
```

Returns a second key of the same bytes, with its public key copied rather than computed again. A key has no copy
constructor, so that every copy of it is one the program asked for by name: one more place the secret lies, zeroed
when that key goes in turn. A key moved from has no bytes to give and is refused.

## Parameters

None.

## Return value

A key of the same bytes.

## Complexity

Constant.

## Exceptions

`logic_error` when the key was moved from.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto key = crypto::x448::private_key::generate();
    auto peer = crypto::x448::private_key::generate();
    auto copy = key.clone();
    println("{} {}", copy == key,
            copy.shared_secret(peer.public_key()) == key.shared_secret(peer.public_key()));
}
```

Output:

```text
true true
```

## See also

- [(constructor)](x448-private_key.md): the move
- [operator==](operator_cmp.md): the comparison in constant time
- [sgcl::crypto::x448::private_key](README.md)
