[sgcl](../../../README.md) › [encoding](../../README.md) › [mixin](../README.md) › [binary_text](README.md)

# sgcl::encoding::mixin::binary_text\<D\>::decode_to

```cpp
expected<size_t, error> decode_to(span<byte> out, string_view text) const;
```

The bytes of a text written into the caller's buffer, nothing allocated: Go's `Decode`. The text is read as
[decode](decode.md) reads it, strict or lenient as the codec is. `out` holds at least
[max_decoded_size](max_decoded_size.md)`(text.size())` bytes; a smaller one is a mistake in the program, refused
before anything is read. The form is a radix codec's, base64's and base32's; hex and ascii85 have static forms of
their own ([hex::decode_to](../../hex/decode_to.md), [ascii85::decode_to](../../ascii85/decode_to.md)).

`text` is a `string_view`, read where it lies with no string made: a [string](../../../core/string/README.md), a
text slice, a `std::string`, a literal and a pointer (up to its NUL) convert to it. So a file's characters and a
secret's are decoded where they lie (a private key's PEM, whose bytes must not pass through managed memory).

A text found wrong has had the bytes before the error written into `out`. `out` does not overlap the text.

## Parameters

| Parameter | Description |
|---|---|
| `out` | the buffer the bytes are written into |
| `text` | the text to decode |

## Return value

The number of bytes written, or the [error](../../error/README.md) with its offset, as [decode](decode.md)'s.

## Complexity

Linear in the size of `text`.

## Exceptions

`length_error` when `out` is smaller than `max_decoded_size(text.size())`.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    array<byte, 10> out = {};
    auto n = encoding::base64::standard.decode_to(out, "aGVsbG8=");
    println("{} {}", *n, string(out.as_span().first(*n)));
    n = encoding::base32::standard.decode_to(out, "NBSWY3DPEE======");
    println("{} {}", *n, string(out.as_span().first(*n)));

    auto bad = encoding::base64::standard.decode_to(out, "aGVs*G8=");
    println(bad.error().message());

    try {
        array<byte, 3> small = {};
        encoding::base64::standard.decode_to(small, "aGVsbG8=");
    } catch (const length_error& e) {
        println(e.what());
    }
}
```

Output:

```text
5 hello
6 hello!
offset 4: invalid character '*'
sgcl: the buffer is smaller than the most the text decodes to
```

## See also

- [max_decoded_size](max_decoded_size.md): the size the buffer needs
- [decode](decode.md): into a vector of its own
- [encode_to](encode_to.md): the other way
- [sgcl::encoding::mixin::binary_text\<D\>](README.md)
