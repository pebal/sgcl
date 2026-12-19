[sgcl](../../README.md) › [encoding](../README.md) › [quoted_printable](../quoted_printable/README.md)

# sgcl::encoding::quoted_printable::encoder

```cpp
#include <sgcl/encoding/quoted_printable.h>   // or <sgcl/encoding.h>

namespace sgcl::encoding {
    class quoted_printable {
    public:
        class encoder;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::encoding::quoted_printable::encoder` is a writer whose bytes go out encoded to another writer, made by
a codec's [encoder_to](../quoted_printable/encoder_to.md) in the codec's form: Go's `quotedprintable.Writer`. A
[write](write.md) encodes its bytes and writes the text to the writer under it; a space or a tab waits for the
byte after it; [close](close.md) writes what waits and leaves the writer under it open, as a MIME part's
boundary follows the text. It declares `io::family::writer` and `io::family::closer`, with `write`, `close` and their
async forms.

## Rules

- A encoder is a handle: one word, a tracked word to the stream's state, made by the codec and shared by its copies
  ([operator==](operator_cmp.md) says whether two are the same). A default-constructed one holds none (`!h`):
  `operator bool` and `==` work on it, and every other operation, those of
  [io::mixin::writer](../../io/mixin/writer/README.md) included, throws `std::logic_error` at the call, an async
  form before its task is made.
- A stream made of one (`io::writer r = h;`, `io::copy`) binds the state, so the handle may go first.
- A failure of the writer under it is kept for good: every later `write` and `close` reports it. A write after `close()` is `io::errc::closed`; nothing is written when the encoder dies without `close()`.
- One thread or task at a time, as on any stream; a write waits as the stream under it does.

## How it works

A write is encoded a piece of 8 KB at a time, each piece's text written to the writer under it before the next
is encoded, as base64's encoder does: the encoder holds the text of one piece (at most about 25 KB, every byte
`=XX` and the soft breaks), whatever the size of the write, and keeps that room for the writes to come. A write
of a megabyte is about a hundred writes to the writer under it; a [buffered_writer](../../io/buffered_writer/README.md)
under it joins them. The room is plain memory the collector counts when it decides to start a cycle, as it counts its
managed pages; [close](close.md) gives it back, and so does the first failed write. An encoder let go of before its
close keeps it until the collector's sweep, counted, so encoders let go of start the next cycle sooner.

Every operation reaches the stream's state through the handle's one word, and its test for an empty handle is one
comparison of that word with null, on the word the call loads anyway. The throw is a call out of line, which an
operation on a handle that holds a stream never makes.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](quoted_printable-encoder.md) | a encoder that holds none, or a copy that shares the stream |
| `(destructor)` | drops the handle; the state is left to the collector |
| `operator=` | the handle of another encoder: both share its stream |

#### Output

| Function | Description |
|---|---|
| [write, async_write](write.md) | encodes bytes into the writer under it |
| [close, async_close](close.md) | writes what waits; the writer under it stays open |

#### Observers

| Function | Description |
|---|---|
| [is_closed](is_closed.md) | whether the encoder was closed |
| [operator bool](operator_bool.md) | whether the handle holds a stream |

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
    io::buffer out;
    auto enc = encoding::quoted_printable::standard.encoder_to(out);
    enc.write("price: 5€ ");
    // the space at the end is escaped
    if (auto done = enc.close(); !done) println("{}", done.error().message());
    println("{}", out.text());
}
```

Output:

```text
price: 5=E2=82=AC=20
```

## See also

- [encoder_to](../quoted_printable/encoder_to.md): what makes one
- [quoted_printable](../quoted_printable/README.md)
