[sgcl](../../../README.md) › [encoding](../../README.md) › [mixin](../README.md) › [binary_text](README.md)

# sgcl::encoding::mixin::binary_text\<D\>::encoded_size

```cpp
constexpr size_t encoded_size(size_t n) const noexcept;
```

The number of characters `n` bytes take: Go's `EncodedLen`, and the size the buffer of
[encode_to](encode_to.md) needs. A padded codec writes a whole group for every group of bytes, the last one included
— four characters for three bytes in base64, `(n + 2) / 3 * 4`, eight for five in base32, `(n + 4) / 5 * 8`; a codec
without padding the characters that carry the bits, `(n * 8 + 5) / 6` and `(n * 8 + 4) / 5`. The form is a radix
codec's, base64's and base32's; hex has a static one of its own ([hex::encoded_size](../../hex/encoded_size.md)),
ascii85 a bound ([ascii85::max_encoded_size](../../ascii85/max_encoded_size.md)).

The arithmetic never wraps: an `n` whose characters no `size_t` can hold gives `SIZE_MAX`, the size no buffer has,
where a wrapped sum would be a small number and a write past the buffer.

## Parameters

| Parameter | Description |
|---|---|
| `n` | the number of bytes |

## Return value

The number of characters, or `SIZE_MAX` when it does not fit a `size_t`.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    println("{} {}", encoding::base64::standard.encoded_size(4),
            encoding::base64::raw_url.encoded_size(4));
    auto raw = encoding::base32::standard.without_padding();
    println("{} {}", encoding::base32::standard.encoded_size(6), raw.encoded_size(6));
    println("{}", encoding::base64::standard.encoded_size(SIZE_MAX) == SIZE_MAX);
}
```

Output:

```text
8 6
16 10
true
```

## See also

- [max_decoded_size](max_decoded_size.md): the other way
- [encode_to](encode_to.md): into the caller's buffer
- [sgcl::encoding::mixin::binary_text\<D\>](README.md)
