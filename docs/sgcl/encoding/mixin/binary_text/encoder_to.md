[sgcl](../../../README.md) › [encoding](../../README.md) › [mixin](../README.md) › [binary_text](README.md)

# sgcl::encoding::mixin::binary_text\<D\>::encoder_to

```cpp
template<class E = D>
requires std::same_as<E, D>
typename E::encoder encoder_to(const io::writer& out) const;
```

A writer that writes the encoding of what it is given to `out`: Go's `NewEncoder`. Whole groups go out at once —
three bytes in base64, five in base32 — the bytes short of a group wait for the next write, and `close()` writes the
last group with its padding and leaves `out` open, as Go's does, since what is written around the text usually goes
on. The encoder is the codec's own class, [base64::encoder](../../base64-encoder/README.md) or
[base32::encoder](../../base32-encoder/README.md) ([close](../../base64-encoder/close.md)): a handle of one word,
made with its state, a managed object holding an 8 KB block and `out`. The form is a radix codec's, base64's and
base32's; hex and ascii85 have static ones of their own ([hex::encoder_to](../../hex/encoder_to.md),
[ascii85::encoder_to](../../ascii85/encoder_to.md)), quoted_printable
[one of lines](../../quoted_printable/encoder_to.md).

`E` is always `D`, and the caller names no argument: the form is a template only so that `D::encoder` is named once
`D` is complete.

## Parameters

| Parameter | Description |
|---|---|
| `out` | the writer the text goes to: any stream of io, a handle of the library, a stream of one's own |

## Return value

The encoder.

## Complexity

Constant.

## Exceptions

`std::invalid_argument` when `out` is an empty writer (default-constructed, or made of an empty stream or a null
pointer); nothing is made.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::buffer out;
    out.write("data:");
    encoding::base64::encoder armored = encoding::base64::standard.encoder_to(out);
    armored.write("hello, ");
    armored.write("world");
    if (auto done = armored.close(); !done) println("{}", done.error().message());
    out.write(";");
    println(out.text());

    io::buffer text;
    encoding::base32::encoder b32 = encoding::base32::hex.encoder_to(text);
    b32.write("foo");
    b32.write("bar");
    if (auto done = b32.close(); !done) println("{}", done.error().message());
    println(text.text());
}
```

Output:

```text
data:aGVsbG8sIHdvcmxk;
CPNMUOJ1E8======
```

## See also

- [base64::encoder](../../base64-encoder/README.md), [base32::encoder](../../base32-encoder/README.md): the streams
- [decoder_from](decoder_from.md): the other way
- [encode](encode.md): the text at once
- [sgcl::encoding::mixin::binary_text\<D\>](README.md)
