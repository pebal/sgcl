[sgcl](../../../README.md) › [encoding](../../README.md) › [mixin](../README.md) › [binary_text](README.md)

# sgcl::encoding::mixin::binary_text\<D\>::decode

```cpp
expected<vector<byte>, error> decode(string_view text) const noexcept;
```

The bytes of a text in the codec's alphabet: Go's `DecodeString`. A strict codec refuses a character outside the
alphabet, a line ending included (and in base32 a lower-case letter), and bits past the data in the last character;
a [lenient](lenient.md) one skips `'\r'` and `'\n'` and takes the bits. A [padded](padded.md) codec wants its
padding, a codec without padding refuses it. In base32 a short group ends only where a byte ends, after 2, 4, 5 or 7
characters, and nothing follows the padding. The form is a radix codec's, base64's and base32's; hex, ascii85 and
quoted_printable decode by forms of their own.

The offset of the error is where the text stops being the start of valid text of the codec; in base64:

| Text | Offset | Why |
|---|---|---|
| `ab*d` | 2 | the character outside the alphabet |
| `Q=` | 1 | the padding where the data cannot end |
| `QQ=x` | 3 | the first character that is not padding inside the padding |
| `QQ==x` | 4 | the first character after the padding |
| `QR==` | 1 | the character with bits past the data (strict) |
| `QQ`, `QQ=` | 2, 3 | the end of a cut text |

base32 places its errors the same way, with groups of eight. Go names the start of the group for a cut text, and
the padding for `Q=` and `QQ=x`, and reads some texts base32 refuses as bytes
([From code written for Go](../../base32/README.md#from-code-written-for-go)). The code is `invalid_character` for a
character outside the alphabet, `unexpected_end` for a cut text and `syntax` for the rest ([errc](../../errc.md)).

## Parameters

| Parameter | Description |
|---|---|
| `text` | the text to decode |

## Return value

The bytes, or the [error](../../error/README.md): its code, its offset and a message,
`offset 4: invalid character 0x0A`.

## Complexity

Linear in the size of `text`.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    for (const char* text : {"aGk=", "aGk", "QQ=x", "QR==", "QQ="}) {
        auto bytes = encoding::base64::standard.decode(text);
        if (bytes) {
            println("{}: {}", text, string(bytes));
        } else {
            println("{}: {}", text, bytes.error().message());
        }
    }
}
```

Output:

```text
aGk=: hi
aGk: offset 3: the last group is not padded
QQ=x: offset 3: expected padding, found 'x'
QR==: offset 1: bits past the data in the last character
QQ=: offset 3: the padding is cut short
```

base32 without padding, its short groups and its upper case:

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto raw = encoding::base32::standard.without_padding();
    for (const char* text : {"MZXW6", "MZXW6YQ", "MFR", "mzxw6", "MZ"}) {
        auto bytes = raw.decode(text);
        if (bytes) {
            println("{}: {}", text, string(bytes));
        } else {
            println("{}: {}", text, bytes.error().message());
        }
    }
}
```

Output:

```text
MZXW6: foo
MZXW6YQ: foob
MFR: offset 3: the input ends inside a byte
mzxw6: offset 0: invalid character 'm'
MZ: offset 1: bits past the data in the last character
```

## See also

- [encode](encode.md): the text of bytes
- [decode_to](decode_to.md): into the caller's buffer
- [decoder_from](decoder_from.md): as a stream
- [lenient](lenient.md): a decoding that takes line endings
- [sgcl::encoding::mixin::binary_text\<D\>](README.md)
