[sgcl](../../README.md) › [crypto](../README.md) › [aes_xts](README.md)

# sgcl::crypto::aes_xts::key_size

```cpp
size_t key_size() const noexcept;
```

The length of the whole key in bytes, both halves: 32 for AES-128, 48 for AES-192, 64 for AES-256, and 0 for an
object moved from, which holds no key.

## Parameters

None.

## Return value

32, 48, 64 or 0.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    crypto::aes_xts xts(crypto::random::bytes(48));
    println("{}", xts.key_size());
    crypto::aes_xts taken = std::move(xts);
    println("{} {}", xts.key_size(), taken.key_size());
}
```

Output:

```text
48
0 48
```

## See also

- [(constructor)](aes_xts.md): sets up the keys
- [sgcl::crypto::aes_xts](README.md)
