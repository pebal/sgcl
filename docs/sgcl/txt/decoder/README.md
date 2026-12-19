[sgcl](../../README.md) › [txt](../README.md)

# sgcl::txt::decoder

```cpp
#include <sgcl/txt/encoding.h>   // or <sgcl/txt.h>

namespace sgcl::txt {
    class decoder;
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::txt::decoder` decodes a text that arrives in pieces — a socket, a file read a buffer at a time, an XML document
read as it comes — where [decode](../decode.md) decodes one that is all there. A character cut by the end of one
piece is finished by the next: a UTF-8 sequence or a UTF-16 pair cut short, a lead byte of Shift_JIS waiting for its
trail, gb18030's four bytes; and ISO-2022-JP's state carries over from piece to piece. At the end of the text
[finish](finish.md) says what is still waiting: a sequence cut short is `U+FFFD`, as in [decode](../decode.md). It is
the stream of the WHATWG's Encoding Standard, Java's `CharsetDecoder`, Go's `transform.Transformer` and Python's incremental decoders, for every
[encoding](../encoding.md). There is no encoder of pieces: every encoder but ISO-2022-JP's keeps nothing between two
characters, and what ISO-2022-JP's writes for one piece is whole (it ends in ASCII), so [encode](../encode.md) of each
piece is already right.

## Rules

- A handle of one word. A copy is a decoder of its own in the same state: what was waiting is cloned, and each then
  decodes without changing the other. A move takes the state over; the decoder moved from is empty (it decodes
  nothing, its encoding is UTF-8 and its offset 0) until a decoder is assigned to it. One decoder is one stream: a
  thread that shares it guards it.
- Nothing is refused: a byte that means nothing is `U+FFFD`, as in `decode`. The strict forms give the first such
  byte as a [decode_error](../decode_error/README.md), counted from the first byte the decoder was given; the strict
  `decode` leaves the decoder as it was before the call, and `finish` leaves it afresh either way.
- The text of the pieces put together is the text `decode` gives of the bytes put together, whatever the cuts.

## How it works

The constructor makes the decoder's state, a managed object of a few words: the encoding, the state of a multi
byte decoder of the Encoding Standard (the lead bytes waiting, ISO-2022-JP's modes) and up to four bytes of a UTF
character cut by the end of a piece. A piece is decoded once, straight into the string returned (three bytes of
UTF-8 a byte of the piece at the most, the room given back when less is used; the strict form of a UTF or single
byte encoding reads the piece once more, for the first byte that means nothing); the bytes a UTF character cut by
the end of the piece leaves are kept in the state and joined to the next piece, a copy of at most four bytes and
that piece. A multi byte encoding keeps its waiting bytes in the decoder's own state and copies nothing. The
strict `decode` saves the state before the piece and puts it back on an error. Nothing is held between two calls
but the state.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](decoder.md) | constructs a decoder of an encoding, a copy or a move |
| [operator=](operator_assign.md) | the state of another decoder, cloned or taken over |
| [decode](decode.md) | decodes a piece, keeping what a character cut by its end needs |
| [finish](finish.md) | the end of the text: what is still waiting, and the decoder afresh |

#### Observers

| Function | Description |
|---|---|
| [from](from.md) | the encoding |
| [offset](offset.md) | how many bytes the decoder has been given |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>
#include <sgcl/txt/encodings/simplified_chinese.h>

using namespace sgcl;

int main() {
    auto bytes = txt::encode("中文😀", txt::encoding::gb18030);
    txt::decoder d(txt::encoding::gb18030);
    string text;
    for (size_t at = 0; at < bytes.size(); at += 3) {
        text = text + d.decode(bytes.as_slice().subslice(at, 3));  // pieces of three bytes
    }
    text = text + d.finish();
    println("{} ({} bytes)", text, bytes.size());
}
```

Output:

```text
中文😀 (8 bytes)
```

## See also

- [decode](../decode.md), [encodings](../encodings.md)
- [sgcl::txt](../README.md)
