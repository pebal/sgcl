[sgcl](../../../README.md) › [encoding](../../README.md) › [mixin](../README.md) › [binary_text](README.md)

# sgcl::encoding::mixin::binary_text\<D\>::encode

```cpp
string encode(span<const byte> data) const;    // (1)
string encode(string_view text) const;         // (2)
```

The text of bytes in the codec's alphabet, the last group padded when the codec is [padded](padded.md) — to four
characters in base64, to eight in base32: Go's `EncodeToString`. The forms are a radix codec's, base64's and
base32's; hex and ascii85 have static forms of their own ([hex::encode](../../hex/encode.md),
[ascii85::encode](../../ascii85/encode.md)), quoted_printable [one of lines](../../quoted_printable/encode.md).

1. The text of `data`: a vector, an array, a slice of either, a raw buffer.
2. The text of the bytes of `text`: `"user:password"` for Basic authentication. The bytes are read where they lie; the
   text is given as a [string_view](../../../core/aliases.md), which every text converts to: a string or a piece of
   one, a `std::string`, a literal, a `char*` or a `const char*` up to its NUL, an array of `char` too, as
   `std::string_view` reads it. A text never reaches (1), nor bytes (2), so the two forms never tie.

The string is made at the size the text takes and written once, in one pass.

## Parameters

| Parameter | Description |
|---|---|
| `data` | the bytes to encode |
| `text` | the text whose bytes are encoded |

## Return value

The text: [encoded_size](encoded_size.md) of the input's size characters.

## Complexity

Linear in the size of the input.

## Exceptions

`length_error` when the text would be longer than a string holds (4 G characters).

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    vector<byte> key = {byte(0xFB), byte(0xFF), byte(0x00)};
    println(encoding::base64::standard.encode(key));
    println(encoding::base64::url.encode(key));
    println(encoding::base64::standard.encode("ala:sekret"));
    println(encoding::base64::raw_standard.encode(string("hi")));

    vector<byte> id = {byte(0x00), byte(0x01), byte(0x02), byte(0xFF)};
    println(encoding::base32::standard.encode(id));
    println(encoding::base32::hex.encode(id));
    println(encoding::base32::standard.encode("fooba"));
}
```

Output:

```text
+/8A
-_8A
YWxhOnNla3JldA==
aGk
AAAQF7Y=
000G5VO=
MZXW6YTB
```

## See also

- [decode](decode.md): the bytes of a text
- [encode_to](encode_to.md): into the caller's buffer
- [encoder_to](encoder_to.md): as a stream
- [sgcl::encoding::mixin::binary_text\<D\>](README.md)
