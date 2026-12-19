[sgcl](../../README.md) › [encoding](../README.md)

# sgcl::encoding::base32

```cpp
#include <sgcl/encoding/base32.h>   // or <sgcl/encoding.h>

namespace sgcl::encoding {
    class base32
    : public mixin::binary_text<base32> {
    public:
        using families = sgcl::families<encoding::family::binary_text>;
    };
}
```

`sgcl::encoding::base32` is the Base32 of [RFC 4648](https://www.rfc-editor.org/rfc/rfc4648) sections 6 and 7: five
bytes as eight characters of an alphabet of 32, letters of one case and digits — a text a person reads aloud or
types, a name on a file system that does not care about case, the secret of a one-time password. It is the same
codec as [base64](../base64/README.md) with five bits a character, and has the same forms,
[mixin::binary_text](../mixin/binary_text/README.md)'s: a value with [encode](../mixin/binary_text/encode.md) and
[decode](../mixin/binary_text/decode.md) as its methods, the two alphabets of the RFC as constants,
[standard](#member-objects) and `hex`, and an alphabet of one's own as a [constructor](base32.md). `std` has no
Base32.

Where it differs from Go is what a decoding accepts: Go has no strict base32, and reads texts this decoding
refuses as some bytes or as none ([From code written for Go](#from-code-written-for-go)).

## Rules

- The rules of [base64](../base64/README.md#rules) hold here with 8 characters for 5 bytes: a codec is plain data
  and lives anywhere; strict by default and [lenient()](../mixin/binary_text/lenient.md) on request; a padded codec
  wants its padding and a codec without padding refuses it; the offset of an error is where the text stops being the
  start of valid base32; the sizes never wrap; `encode_to` and `decode_to` allocate nothing; the streams are
  handles.
- **The letters are upper case**, as the RFC writes them; a lower-case letter is outside the alphabet. A program
  that takes either case makes an alphabet of its own for the lower case, or upper-cases the text first.
- **A short group without padding ends only where a byte ends**: after 2, 4, 5 or 7 characters. `MFR`, three
  characters, one byte and seven bits more, is refused at its end.
- **What follows the padding is refused**: `MY======M` fails at the `M` after the padding.

### From code written for Go

| With Go | With sgcl::encoding |
|---|---|
| `base32.StdEncoding`, `HexEncoding` | `base32::standard`, `base32::hex`; the members of [base64](../base64/README.md) |
| `base32.NewEncoding(alphabet)`, `WithPadding(base32.NoPadding)` | `base32(alphabet, padding)`, `base32(alphabet, nullopt)`, `without_padding()` |
| a decoding that takes bits past the data (Go has no strict base32) | `lenient()`; the default refuses them |
| `MY======M`: a group of fewer than eight characters after a padded one dropped, whatever it holds (`f`) | refused at the `M` |
| `MFR`: a short group that ends inside a byte taken for nothing, with no error | refused at its end |
| `NoPadding` taking the byte `0xFF` for padding (its `NoPadding` is -1, and -1 as a byte is `0xFF`) | `0xFF` is a character outside the alphabet |
| `EncodeToString`, `DecodeString`, `Encode`, `Decode`, `EncodedLen`, `DecodedLen` | `encode`, `decode`, `encode_to`, `decode_to`, `encoded_size`, `max_decoded_size` |
| `NewEncoder`, `NewDecoder` | `encoder_to(w)`, `decoder_from(r)` |

The tests hold both sides to each of these differences by name.

## Member types

| Type | Definition |
|---|---|
| `error` | [encoding::error](../error/README.md) |
| `encoder` | [base32::encoder](../base32-encoder/README.md): a writer that encodes into another writer |
| `decoder` | [base32::decoder](../base32-decoder/README.md): a reader of the bytes another reader's text decodes to |

## Member objects

| Constant | Description |
|---|---|
| `standard` | `static`: RFC 4648 section 6, `A`–`Z` and `2`–`7`, padded with `=` |
| `hex` | `static`: section 7, "base32hex", `0`–`9` and `A`–`V`, which keeps the order of the bytes in the order of the text; padded with `=` |

Both are constant expressions.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](base32.md) | a codec of an alphabet of one's own |

#### From encoding::mixin::binary_text

The forms of a radix codec, the same in base64 and base32 ([mixin::binary_text](../mixin/binary_text/README.md),
the provider of the radix codecs); a function over [family::binary_text](../family/binary_text.md) takes the class.

| Function | Description |
|---|---|
| [without_padding](../mixin/binary_text/without_padding.md) | the same codec without padding |
| [lenient](../mixin/binary_text/lenient.md) | the same codec, its decoding lenient |
| [padded](../mixin/binary_text/padded.md) | whether the codec pads its last group |
| [is_lenient](../mixin/binary_text/is_lenient.md) | whether its decoding is lenient |
| [encode](../mixin/binary_text/encode.md) | the text of bytes |
| [decode](../mixin/binary_text/decode.md) | the bytes of a text |
| [encoded_size](../mixin/binary_text/encoded_size.md) | the characters a number of bytes takes |
| [max_decoded_size](../mixin/binary_text/max_decoded_size.md) | the most bytes a number of characters decodes to |
| [encode_to](../mixin/binary_text/encode_to.md) | the text of bytes, into the caller's buffer |
| [decode_to](../mixin/binary_text/decode_to.md) | the bytes of a text, into the caller's buffer |
| [encoder_to](../mixin/binary_text/encoder_to.md) | a writer that writes the encoding of what it is given to another writer |
| [decoder_from](../mixin/binary_text/decoder_from.md) | a reader of the bytes another reader's text decodes to |

## Complexity

Linear in the size of the input: the group loops of [base64](../base64/README.md#complexity) (not its steps of
sixteen groups), a group of five bytes into a word and eight characters out of it.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    println(encoding::base32::standard.encode("foobar"));
    println(encoding::base32::hex.encode("foobar"));
    // the secret of a one-time password: base32 without padding
    auto secret = encoding::base32::standard.without_padding().decode("JBSWY3DPEHPK3PXP");
    println("{} bytes", secret->size());
    // strict: the bits past the data must be zero
    auto odd = encoding::base32::standard.decode("MZ======");
    println(odd.error().message());
    println("{} byte", encoding::base32::standard.lenient().decode("MZ======")->size());
}
```

Output:

```text
MZXW6YTBOI======
CPNMUOJ1E8======
10 bytes
offset 1: bits past the data in the last character
1 byte
```

## See also

- [base32::encoder](../base32-encoder/README.md), [base32::decoder](../base32-decoder/README.md): the streams
- [base64](../base64/README.md): the same codec with six bits a character
- [hex](../hex/README.md): four bits a character
- [error](../error/README.md), [errc](../errc.md): why a text is not base32, and where
- [family::binary_text](../family/binary_text.md): the family it declares
- [sgcl::encoding](../README.md)
