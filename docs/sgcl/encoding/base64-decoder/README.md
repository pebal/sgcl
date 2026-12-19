[sgcl](../../README.md) › [encoding](../README.md) › [base64](../base64/README.md)

# sgcl::encoding::base64::decoder

```cpp
#include <sgcl/encoding/base64.h>   // or <sgcl/encoding.h>

namespace sgcl::encoding {
    class base64 {
    public:
        class decoder;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::encoding::base64::decoder` is a reader of the bytes another reader's text decodes to: Go's
`base64.NewDecoder`, made by a codec's [decoder_from](../mixin/binary_text/decoder_from.md) with the codec's
alphabet, padding and strictness. The text may come in pieces of any size; a [read](read.md) into a buffer smaller
than a group gets the group through the decoder. It declares `io::family::reader`, with `read` and its async form, so it goes wherever
io takes a reader: `io::copy(file, plain)`, a `buffered_reader` over it.

A text the codec refuses fails the read that reaches it, after the bytes before the error were handed out, and
every read after. The read's `io::error` has the code in the `encoding` category, and
[last_error](last_error.md) holds the [error](../error/README.md) with its offset in the text.

## Rules

- A decoder is a handle: one word, a tracked word to the stream's state, made by the codec
  (`encoding::base64::decoder plain = encoding::base64::standard.decoder_from(r);`) and shared by its copies
  ([operator==](operator_cmp.md) says whether two are the same). A default-constructed one holds none (`!plain`):
  `operator bool` and `==` work on it, and every other operation, those of
  [io::mixin::reader](../../io/mixin/reader/README.md) included, throws `std::logic_error` at the call, an async
  form before its task is made.
- A stream made of one (`io::reader r = plain;`, `io::copy`) binds the state, so the handle may go first.
- The state is a managed object that holds its block, 8 KB of `array<byte, N>` as io's buffers are, and the
  reader under it. The text is read into the block and decoded straight into the caller's buffer.
- One thread or task at a time, as on any stream; a read waits as the reader under it does.

## How it works

Every operation reaches the stream's state through the handle's one word, and its test for an empty handle is one
comparison of that word with null, on the word the call loads anyway. The throw is a call out of line, which an
operation on a handle that holds a stream never makes: measured on reads of 256 bytes, neither is slower for the
test.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](base64-decoder.md) | a decoder that holds none, or a copy that shares the stream |
| `(destructor)` | drops the handle; the state is left to the collector |
| `operator=` | the handle of another decoder: both share its stream |

#### Input

| Function | Description |
|---|---|
| [read, async_read](read.md) | decoded bytes into a buffer |

#### Observers

| Function | Description |
|---|---|
| [last_error](last_error.md) | where the text went wrong, or why the reader under it failed |
| [operator bool](operator_bool.md) | whether the handle holds a stream |

#### From io::mixin::reader

The reads of every reader of the library ([io::mixin::reader](../../io/mixin/reader/README.md)), through the decoder's own read.

| Function | Description |
|---|---|
| [read_full](../../io/mixin/reader/read_full.md), [async_read_full](../../io/mixin/reader/read_full.md) | a buffer filled whole |
| [read_all](../../io/mixin/reader/read_all.md), [async_read_all](../../io/mixin/reader/read_all.md) | the bytes to the end |
| [read_all_text](../../io/mixin/reader/read_all_text.md), [async_read_all_text](../../io/mixin/reader/read_all_text.md) | the bytes to the end as a string |
| [copy_to](../../io/mixin/reader/copy_to.md), [async_copy_to](../../io/mixin/reader/copy_to.md) | the bytes to the end into a writer |

## Non-member functions

| Function | Description |
|---|---|
| [operator==](operator_cmp.md) | whether two handles share one stream |

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::buffer text;
    text.write("aGVsbG8sIHdvcmxk");
    encoding::base64::decoder plain = encoding::base64::standard.decoder_from(text);
    array<byte, 6> chunk;
    for (;;) {
        auto n = plain.read(chunk);
        if (!n || *n == 0) {
            break;
        }
        println("'{}'", string(chunk.as_span().first(*n)));
    }
}
```

Output:

```text
'hello,'
' world'
```

## See also

- [decoder_from](../mixin/binary_text/decoder_from.md): the decoder of a codec
- [base64::encoder](../base64-encoder/README.md): the other way
- [io streams](../../io/README.md)
- [sgcl::encoding::base64](../base64/README.md)
