[sgcl](../../README.md) › [crypto](../README.md) › [kmac128](README.md)

# sgcl::crypto::kmac128::kmac128

```cpp
explicit kmac128(span<const byte> key, size_t tag_size = 32,    // (1)
                 span<const byte> customization = {});
kmac128(kmac128&& other) noexcept;                              // (2)
kmac128(const kmac128&) = delete;                               // (3)
```

1. A MAC under `key`, of tags of `tag_size` bytes, under `customization`: cSHAKE128 with the function name "KMAC"
   and the customization, the key absorbed after them (SP 800-185 §4.3). `kmac256`'s default tag is 64 bytes.
2. Takes the states and the tag's length of `other` over; `other` is zeroed, its `tag_size()` 0.
3. The key's states are not copied by accident: a copy is [clone](clone.md).

## Parameters

| Parameter | Description |
|---|---|
| `key` | the key, bytes (a text through `as_span()`), any length |
| `tag_size` | the tag's length in bytes, 1 or more |
| `customization` | a string of the program's, bytes (a text through `as_span()`) |
| `other` | the MAC whose states are taken over |

## Complexity

Linear in the lengths of `key` and `customization`.

## Exceptions

- (1) `invalid_argument` when `tag_size` is 0.
- (2) None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    vector<byte> key = encoding::hex::decode(
        "404142434445464748494a4b4c4d4e4f505152535455565758595a5b5c5d5e5f").value();
    crypto::kmac128 mac(key, 16, string("files").as_span());
    mac.update("contents");
    println("{} {}", mac.tag_size(), mac.value().size());
    try {
        crypto::kmac128 none(key, 0);
    } catch (const invalid_argument& e) {
        println("{}", e.what());
    }
}
```

Output:

```text
16 16
sgcl::crypto::kmac: a tag of 0 bytes
```

## See also

- [of](of.md): a tag in one call
- [clone](clone.md): a copy, made on purpose
- [sgcl::crypto::kmac128](README.md)
