[sgcl](../../README.md) › [crypto](../README.md) › [aes_siv](README.md)

# sgcl::crypto::aes_siv::aes_siv

```cpp
explicit aes_siv(span<const byte> key);    // (1)
aes_siv(aes_siv&& other) noexcept;         // (2)
aes_siv(const aes_siv&) = delete;          // (3)
```

1. Sets up `key`: its first half the key of S2V's CMAC (and CMAC's two subkeys, RFC 4493 §2.3), its second half the
   cipher's, AES-128, AES-192 or AES-256 by the length.
2. Takes the key of `other` over; `other` is overwritten with zeros and holds no key, its `key_size()` 0, and any
   call on it but the assignment and the destructor throws `logic_error`.
3. The key is not copied by accident: a copy of a secret is [clone](clone.md).

## Parameters

| Parameter | Description |
|---|---|
| `key` | 32, 48 or 64 bytes |
| `other` | the object whose key is taken over |

## Complexity

Constant: two key schedules and one block.

## Exceptions

- (1) `invalid_argument` when `key` is not 32, 48 or 64 bytes.
- (2) None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    crypto::aes_siv siv(vector<byte>(64));
    println("{}", siv.key_size());
    try {
        crypto::aes_siv wrong(vector<byte>(16));
    } catch (const invalid_argument& e) {
        println("{}", e.what());
    }
}
```

Output:

```text
64
sgcl::crypto::aes_siv: a key of 16 bytes, not 32, 48 or 64
```

## See also

- [from_key](from_key.md): a key that came with data
- [clone](clone.md): a copy of the key, made on purpose
- [sgcl::crypto::aes_siv](README.md)
