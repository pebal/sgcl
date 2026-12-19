[sgcl](../../../README.md) › [encoding](../../README.md) › [mixin](../README.md) › [binary_text](README.md)

# sgcl::encoding::mixin::binary_text\<D\>::decoder_from

```cpp
template<class E = D>
requires std::same_as<E, D>
typename E::decoder decoder_from(const io::reader& in) const;
```

A reader of the bytes the text of `in` decodes to: Go's `NewDecoder`. The text may come in pieces of any size, and
is read as [decode](decode.md) reads it, strict or lenient as the codec is. An invalid text fails the read that
reaches it, after the bytes before the error were handed out, and every read after; the decoder's `last_error()`
([base64::decoder::last_error](../../base64-decoder/last_error.md)) holds the [error](../../error/README.md) with
its offset in the text. The decoder is the codec's own class, [base64::decoder](../../base64-decoder/README.md) or
[base32::decoder](../../base32-decoder/README.md): a handle of one word, made with its state, a managed object
holding an 8 KB block and `in`. The form is a radix codec's, base64's and base32's; hex and ascii85 have static ones
of their own ([hex::decoder_from](../../hex/decoder_from.md),
[ascii85::decoder_from](../../ascii85/decoder_from.md)), quoted_printable [one of its
own](../../quoted_printable/decoder_from.md).

`E` is always `D`, and the caller names no argument: the form is a template only so that `D::decoder` is named once
`D` is complete.

## Parameters

| Parameter | Description |
|---|---|
| `in` | the reader of the text: any stream of io, a handle of the library, a stream of one's own |

## Return value

The decoder.

## Complexity

Constant.

## Exceptions

`std::invalid_argument` when `in` is an empty reader (default-constructed, or made of an empty stream or a null
pointer); nothing is made.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::buffer text;
    text.write("aGVsbG8sIHdvcmxk");
    encoding::base64::decoder plain = encoding::base64::standard.decoder_from(text);
    println(plain.read_all_text().value());

    io::buffer b32;
    b32.write("MZXW6YTBOI======");
    println(encoding::base32::standard.decoder_from(b32).read_all_text().value());
}
```

Output:

```text
hello, world
foobar
```

## See also

- [base64::decoder](../../base64-decoder/README.md), [base32::decoder](../../base32-decoder/README.md): the streams
- [encoder_to](encoder_to.md): the other way
- [decode](decode.md): the bytes at once
- [sgcl::encoding::mixin::binary_text\<D\>](README.md)
