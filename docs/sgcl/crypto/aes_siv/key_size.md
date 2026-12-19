[sgcl](../../README.md) › [crypto](../README.md) › [aes_siv](README.md)

# sgcl::crypto::aes_siv::key_size

```cpp
size_t key_size() const noexcept;
```

The length of the key in bytes, both halves: 32, 48 or 64, and 0 for an object moved from, which holds no key.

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
    crypto::aes_siv siv(vector<byte>(32));
    println("{}", siv.key_size());
    crypto::aes_siv taken = std::move(siv);
    println("{} {}", siv.key_size(), taken.key_size());
}
```

Output:

```text
32
0 32
```

## See also

- [(constructor)](aes_siv.md): sets up a key of 32, 48 or 64 bytes
- [sgcl::crypto::aes_siv](README.md)
