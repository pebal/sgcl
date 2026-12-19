[sgcl](../../README.md) › [encoding](../README.md) › [family](README.md)

# sgcl::encoding::family::binary_text

```cpp
#include <sgcl/encoding/family.h>   // or <sgcl/encoding.h>

namespace sgcl::encoding::family {
    struct binary_text;  // encode(data) and encode(text) -> string, decode(text) -> expected<vector<byte>, error>,
                         // encoder_to(writer), decoder_from(reader)
}
```

The family of the codecs of bytes as text: whatever gives the text of bytes, `encode`, the bytes of a text or the
place where the text stops being valid, `decode`, the same two as streams, `encoder_to` and `decoder_from`, and
declares the family in one line. Its members are [base64](../base64/README.md), [base32](../base32/README.md),
[hex](../hex/README.md), [ascii85](../ascii85/README.md) and [quoted_printable](../quoted_printable/README.md).
What they all share is those five; the forms of a radix codec — `encode_to`, `decode_to`, `encoded_size`,
`max_decoded_size`, `padded`, `lenient` and the rest — are base64's and base32's, hex and ascii85 have static forms
of their own of some of them, and quoted_printable, which encodes lines, has none. The family is static: a codec is a
plain value used where it is named, and nothing keeps a codec whose type it does not know past a call.

## Contract

What a function over `const req::declares<encoding::family::binary_text> auto&` may call.

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `encode(data)` | `encode(span<const byte>) const`, giving a `string` | the text of the bytes | required | the codec's, linear in the bytes |
| `encode(text)` | `encode(const string&) const` or a form a `const string&` reaches (the library's codecs take a `string_view`), giving a `string` | the text of the string's bytes | required | linear in the text |
| `decode(text)` | `decode(const string&) const` or a form a `const string&` reaches (the library's codecs take a `string_view`), exactly `expected<vector<byte>, encoding::error>` | the bytes, or the [error](../error/README.md) with the offset of the first character that is not of the format | required | linear in the text |
| `encoder_to(writer)` | `encoder_to(const io::writer&) const`, giving a member of [io::family::writer](../../io/family/writer.md) | a writer that writes the encoding of what it is given to the writer | required | the stream made |
| `decoder_from(reader)` | `decoder_from(const io::reader&) const`, giving a member of [io::family::reader](../../io/family/reader.md) | a reader of the bytes the reader's text decodes to | required | the stream made |

Every member is called on a `const` object, and a static form called through an object passes (`hex`'s and
`ascii85`'s are static). The contract asks for no `noexcept`.

## Implications

`binary_text` implies nothing and is implied by nothing.

## Provider

[mixin::binary_text\<D\>](../mixin/binary_text/README.md) is the whole of the radix codecs, a value of an alphabet,
a padding and a strict or lenient decoding: the contract's five and the radix forms over the radix the class holds,
written once for base64 and base32, which derive it. hex, ascii85 and quoted_printable derive nothing: their forms
are their own. The provider reads the radix through a private member of the class it is a friend of, so it is the
library's codecs' and not a base for a class of the program.

## Value

None. Nobody keeps "any codec" past a call, and a codec is a plain value used where it is named.

## The form of a function

- A function over any codec takes the full class, `const req::declares<encoding::family::binary_text> auto& c`,
  and calls `c.encode(data)`, `c.decode(text)`, `c.encoder_to(out)`: the class's own members run, base64's from its
  provider and hex's static ones alike, and nothing is made at the call beyond what the call makes. A task takes
  it by value, a copy of the codec; a function that needs a radix form asks for it in its own `requires`.
- A test checks membership with `static_assert(req::declares<T, encoding::family::binary_text>)`, and its negation
  for a type outside the family: [pem](../pem/README.md), the streams
  ([base64::encoder](../base64-encoder/README.md)), a class of the program with the five members and no line.

## A class of the program

A class joins by the line, `using families = sgcl::families<encoding::family::binary_text>;`, and the five members
of the contract's shape; every function of the form above takes it then.

## Satisfied by

- [base64](../base64/README.md), [base32](../base32/README.md), [hex](../hex/README.md),
  [ascii85](../ascii85/README.md), [quoted_printable](../quoted_printable/README.md);
- a class with the line and the five members.

Not by [pem](../pem/README.md), whose text is a block between two lines with a label, nor by the codecs' streams
(`base64::encoder`, `base64::decoder`), the values of a format or the binary numbers, nor by a class with the same
members and no line.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

// Any codec: the text of a key and whether it reads back
void show(const req::declares<encoding::family::binary_text> auto& codec, const vector<byte>& key) {
    string text = codec.encode(key);
    auto back = codec.decode(text);
    println("{} {}", text, back && *back == key);
}

int main() {
    vector<byte> key = {byte(0xDE), byte(0xAD), byte(0xBE), byte(0xEF)};
    show(encoding::base64::standard, key);
    show(encoding::base32::hex, key);
    encoding::hex digits;
    encoding::ascii85 adobe;
    show(digits, key);
    show(adobe, key);
    println("{} {}", req::declares<encoding::quoted_printable, encoding::family::binary_text>,
            req::declares<encoding::base64::encoder, encoding::family::binary_text>);
}
```

Output:

```text
3q2+7w== true
RQMRTRO= true
deadbeef true
hQ=N\ true
true false
```

## See also

- [The families of encoding](README.md)
- [mixin::binary_text](../mixin/binary_text/README.md): the radix codecs' provider
- [base64](../base64/README.md), [base32](../base32/README.md), [hex](../hex/README.md),
  [ascii85](../ascii85/README.md), [quoted_printable](../quoted_printable/README.md): the members
- [req::declares](../../core/req/declares.md)
