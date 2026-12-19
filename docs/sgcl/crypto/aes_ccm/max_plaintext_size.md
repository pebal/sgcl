[sgcl](../../README.md) › [crypto](../README.md) › [aes_ccm](README.md)

# sgcl::crypto::aes_ccm::max_plaintext_size

```cpp
static constexpr uint64_t max_plaintext_size(size_t nonce_size) noexcept;
```

The longest plaintext a seal takes under a nonce of `nonce_size` bytes: the rest of the 16-byte block, 15 - n bytes,
holds the message's length (SP 800-38C §A.1), so 2^(8(15 - n)) - 1, and for a nonce of 7 bytes the largest 64-bit
number. A longer plaintext is `length_error` from `seal`, and sealed data longer than it does not open.

## Parameters

| Parameter | Description |
|---|---|
| `nonce_size` | the nonce's length, 7 to 13 |

## Return value

The bytes, as a `uint64_t`.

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
    for (size_t n : {13, 12, 11, 8}) {
        println("{} {}", n, crypto::aes_ccm::max_plaintext_size(n));
    }
}
```

Output:

```text
13 65535
12 16777215
11 4294967295
8 72057594037927935
```

## See also

- [aes_ccm](README.md): the rules of the nonce
- [sgcl::crypto::aes_ccm](README.md)
