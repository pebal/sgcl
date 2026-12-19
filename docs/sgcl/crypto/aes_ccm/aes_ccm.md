[sgcl](../../README.md) › [crypto](../README.md) › [aes_ccm](README.md)

# sgcl::crypto::aes_ccm::aes_ccm

```cpp
explicit aes_ccm(span<const byte> key, size_t tag_size = 16);    // (1)
aes_ccm(aes_ccm&& other) noexcept;                               // (2)
aes_ccm(const aes_ccm&) = delete;                                // (3)
```

1. Sets up `key`, AES-128, AES-192 or AES-256 by its length, and the tag's length every seal adds and every open
   expects. The path, the processor's instructions or the portable code, is chosen here, from the processor alone.
2. Takes the key and the tag's length of `other` over; `other` is overwritten with zeros and holds no key, its
   `key_size()` 0, and any call on it but the assignment and the destructor throws `logic_error`.
3. The key is not copied by accident: a copy of a secret is [clone](clone.md).

## Parameters

| Parameter | Description |
|---|---|
| `key` | 16, 24 or 32 bytes |
| `tag_size` | the tag's length: 4, 6, 8, 10, 12, 14 or 16 bytes |
| `other` | the object whose key is taken over |

## Complexity

Constant: the key schedule.

## Exceptions

- (1) `invalid_argument` when `key` is not 16, 24 or 32 bytes, or `tag_size` is not an even number of 4 to 16.
- (2) None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    vector<byte> key = encoding::hex::decode("404142434445464748494a4b4c4d4e4f").value();
    // SP 800-38C, example 1: a nonce of 7 bytes, a tag of 4
    crypto::aes_ccm ccm(key, 4);
    vector<byte> nonce = encoding::hex::decode("10111213141516").value();
    vector<byte> header = encoding::hex::decode("0001020304050607").value();
    println(encoding::hex::encode(ccm.seal(nonce, encoding::hex::decode("20212223").value(), header)));
    try {
        crypto::aes_ccm odd(key, 5);
    } catch (const invalid_argument& e) {
        println("{}", e.what());
    }
}
```

Output:

```text
7162015b4dac255d
sgcl::crypto::aes_ccm: a tag of 5 bytes, not 4, 6, 8, 10, 12, 14 or 16
```

## See also

- [from_key](from_key.md): a key that came with data
- [tag_size](tag_size.md): the tag's length
- [clone](clone.md): a copy of the key, made on purpose
- [sgcl::crypto::aes_ccm](README.md)
