[sgcl](../../README.md) › [crypto](../README.md) › [aes_xts](README.md)

# sgcl::crypto::aes_xts::aes_xts

```cpp
explicit aes_xts(span<const byte> key);    // (1)
aes_xts(aes_xts&& other) noexcept;         // (2)
aes_xts(const aes_xts&) = delete;          // (3)
```

1. Sets up `key`, two AES keys of equal length one after the other, the data's first and the tweak's second:
   AES-128, AES-192 or AES-256 by the length of a half. The path, the processor's instructions or the portable code,
   is chosen here, from the processor alone.
2. Takes the keys of `other` over; `other` is overwritten with zeros and holds no key, its `key_size()` 0, and any
   call on it but the assignment and the destructor throws `logic_error`.
3. The keys are not copied by accident: a copy of a secret is [clone](clone.md).

## Parameters

| Parameter | Description |
|---|---|
| `key` | 32, 48 or 64 bytes, two different halves |
| `other` | the object whose keys are taken over |

## Complexity

Constant: the two key schedules and the inverse cipher's.

## Exceptions

- (1) `invalid_argument` when `key` is not 32, 48 or 64 bytes, or its two halves are equal.
- (2) None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    crypto::aes_xts xts(crypto::random::bytes(32));
    println("{}", xts.key_size());
    try {
        crypto::aes_xts same(vector<byte>(32));  // both halves zero
    } catch (const invalid_argument& e) {
        println("{}", e.what());
    }
}
```

Output:

```text
32
sgcl::crypto::aes_xts: the data key and the tweak key are the same
```

## See also

- [from_key](from_key.md): a key that came with data
- [clone](clone.md): a copy of the keys, made on purpose
- [sgcl::crypto::aes_xts](README.md)
