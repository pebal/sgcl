[sgcl](../../../README.md) › [encoding](../../README.md) › [mixin](../README.md)

# sgcl::encoding::mixin::binary_text\<D\>

```cpp
#include <sgcl/encoding/mixin/binary_text.h>   // or <sgcl/encoding.h>

namespace sgcl::encoding::mixin {
    template<class D>
    class binary_text;
}
```

`sgcl::encoding::mixin::binary_text<D>` is the provider of the radix codecs of
[family::binary_text](../../family/binary_text.md), the codecs of bytes as text: a value of an alphabet, a padding
and a strict or lenient decoding over 2^6 or 2^5 characters, [base64](../../base64/README.md) and
[base32](../../base32/README.md). It carries the whole of such a codec, once for both: [encode](encode.md) and
[decode](decode.md), the same into the caller's buffer with the sizes it needs, the variants
[without_padding](without_padding.md) and [lenient](lenient.md), and the streams [encoder_to](encoder_to.md) and
[decoder_from](decoder_from.md). base64 and base32 have no forms of their own: every one below is the provider's,
over the alphabet and the table back the codec holds.

The class declares [family::binary_text](../../family/binary_text.md) in its own `families` line; the provider
declares nothing. The other members of the family — [hex](../../hex/README.md), [ascii85](../../ascii85/README.md)
and [quoted_printable](../../quoted_printable/README.md) — do not derive it: hex and ascii85 have nothing to choose,
no alphabet, no padding and no strictness, so their forms are static (`encoding::hex::encode(b)`), and
quoted_printable encodes lines, not groups, with no buffer of the caller's and no sizes.

## Rules

- **What the class gives.** `D` names itself as the argument (`class base64 : public mixin::binary_text<base64>`),
  declares [family::binary_text](../../family/binary_text.md) in its own line, holds its radix and gives it through
  a private `_radix()`, has a private constructor from a radix, and names the provider a friend. The provider's
  default constructor checks `_radix()` where `D` is complete. The radix is the library's own, so the provider is
  the library's codecs' and not a base for a codec of the program, which joins the family by its line and forms of
  its own, as hex does.
- **The provider reaches the class through `self()`**, a cast of itself to `D`, and reads the radix there. A method
  the class declared under a provider's name would hide the provider's by ordinary lookup; base64 and base32
  declare none.
- **A codec is a value.** The forms read the codec they are called on and change nothing in it:
  [without_padding](without_padding.md) and [lenient](lenient.md) give a new codec, the constants stay constants.
  They are `constexpr` where they were: a codec made from a constant in a `constexpr` is checked at compile time.
- **The streams are the class's own.** [encoder_to](encoder_to.md) gives a `D::encoder`
  ([base64::encoder](../../base64-encoder/README.md), [base32::encoder](../../base32-encoder/README.md)) and
  [decoder_from](decoder_from.md) a `D::decoder`, handles of one word each.
- **An empty base.** The codec keeps its size and its layout, plain data, trivially copied, a global and a `std`
  container included. The provider's default constructor is public, its copy constructor and assignment protected:
  it is copied only with its class.
- **The families it looks at.** None: it calls the class's own members by name, whatever else the class declares.

## How it works

The forms are inline in the provider's header, each a static call: it reads the radix the codec holds and calls the
module's coder of that radix. [encode](encode.md) takes bytes as a `span<const byte>` and a text as a
[string_view](../../../core/aliases.md), the text's bytes read where they lie with no string made of them, and
[decode](decode.md) reads its text as a `string_view` too; no text converts to a span of bytes, nor bytes to a view,
so a literal, a string or a `std::string` reaches the text form and bytes the bytes form, one form each.
[encode](encode.md) makes the string once, at its final size; [encode_to](encode_to.md) and [decode_to](decode_to.md)
write into the caller's buffer and allocate nothing; the sizes and the variants are arithmetic on the codec's fields.
Nothing is added to the coder's own work: the call through the provider costs what the coder costs.

## Template parameters

| Parameter | Description |
|---|---|
| `D` | The codec that derives the provider and names itself as the argument (`class base64 : public mixin::binary_text<base64>`). It declares [family::binary_text](../../family/binary_text.md) in its own line and gives its radix through a private `_radix()`, the provider a friend. |

## Member functions

| Function | Description |
|---|---|
| `(constructor)` | public and default; the copy constructor and the assignment protected |

#### Variants

| Function | Description |
|---|---|
| [without_padding](without_padding.md) | the same codec without padding |
| [lenient](lenient.md) | the same codec, its decoding lenient |

#### Observers

| Function | Description |
|---|---|
| [padded](padded.md) | whether the codec pads its last group |
| [is_lenient](is_lenient.md) | whether its decoding is lenient |

#### Encoding and decoding

| Function | Description |
|---|---|
| [encode](encode.md) | the text of bytes |
| [decode](decode.md) | the bytes of a text |
| [encoded_size](encoded_size.md) | the characters a number of bytes takes |
| [max_decoded_size](max_decoded_size.md) | the most bytes a number of characters decodes to |
| [encode_to](encode_to.md) | the text of bytes, into the caller's buffer |
| [decode_to](decode_to.md) | the bytes of a text, into the caller's buffer |

#### Streams

| Function | Description |
|---|---|
| [encoder_to](encoder_to.md) | a writer that writes the encoding of what it is given to another writer |
| [decoder_from](decoder_from.md) | a reader of the bytes another reader's text decodes to |

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

#include <concepts>

using namespace sgcl;

int main() {
    // the forms of a radix codec: the same in base64 and base32
    auto raw = encoding::base64::url.without_padding();
    println("{} {} {}", encoding::base64::url.encode("ala?"), raw.encode("ala?"), raw.padded());
    println("{} {}", encoding::base32::standard.encode("ala"), encoding::base32::standard.encoded_size(3));
    // hex: a member of the family with static forms of its own
    println("{} {}", encoding::base64::standard.encode("ala"), encoding::hex().encode("ala"));
    println("{}", std::derived_from<encoding::hex, encoding::mixin::binary_text<encoding::hex>>);
}
```

Output:

```text
YWxhPw== YWxhPw false
MFWGC=== 8
YWxh 616c61
false
```

## See also

- [family::binary_text](../../family/binary_text.md): what `D` declares and has, and what a function over any
  member takes
- [base64](../../base64/README.md), [base32](../../base32/README.md): the radix codecs, their alphabets and how they
  differ from Go
- [req::declares](../../../core/req/declares.md): how a function takes a member and a test checks one
- [the mixins of encoding](../README.md)
