[sgcl](../../README.md) › [crypto](../README.md) › [aes_gcm_siv](README.md)

# sgcl::crypto::aes_gcm_siv::key_size

```cpp
size_t key_size() const noexcept;
```

The length of the key in bytes: 16 for AES-128, 32 for AES-256, and 0 for an object moved from, which holds no key.

## Parameters

None.

## Return value

16, 32 or 0.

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
    crypto::aes_gcm_siv siv(vector<byte>(32));
    println("{}", siv.key_size());
    crypto::aes_gcm_siv taken = std::move(siv);
    println("{} {}", siv.key_size(), taken.key_size());
}
```

Output:

```text
32
0 32
```

## See also

- [(constructor)](aes_gcm_siv.md): sets up a key of 16 or 32 bytes
- [sgcl::crypto::aes_gcm_siv](README.md)
