[sgcl](../../README.md) › [crypto](../README.md) › [kmac128](README.md)

# sgcl::crypto::kmac128::of

```cpp
static vector<byte> of(span<const byte> data, span<const byte> key, size_t tag_size = 32,
                       span<const byte> customization = {});
```

The tag of `data` under `key` in one call, the data first and the key after it, as [hmac](../hmac/of.md)'s.
`kmac256`'s default tag is 64 bytes.

## Parameters

| Parameter | Description |
|---|---|
| `data` | the message, bytes (a text through `as_span()`) |
| `key` | the key, bytes (a text through `as_span()`), any length |
| `tag_size` | the tag's length in bytes, 1 or more |
| `customization` | a string of the program's |

## Return value

The tag, `tag_size` bytes.

## Complexity

Linear in the lengths of `data` and `key`.

## Exceptions

`invalid_argument` when `tag_size` is 0.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    // SP 800-185's KMAC sample #4: KMAC256
    vector<byte> key = encoding::hex::decode(
        "404142434445464748494a4b4c4d4e4f505152535455565758595a5b5c5d5e5f").value();
    vector<byte> data = encoding::hex::decode("00010203").value();
    println(encoding::hex::encode(
        crypto::kmac256::of(data, key, 64, string("My Tagged Application").as_span())));
}
```

Output:

```text
20c570c31346f703c9ac36c61c03cb64c3970d0cfc787e9b79599d273a68d2f7f69d4cc3de9d104a351689f27cf6f5951f0103f33f4f24871024d9c27773a8dd
```

## See also

- [(constructor)](kmac128.md): the key alone, for a message in pieces
- [verify](verify.md): checks a received tag
- [sgcl::crypto::kmac128](README.md)
