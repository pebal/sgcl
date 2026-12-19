[sgcl](../../README.md) › [compress](../README.md) › [lzw](../lzw/README.md)

# sgcl::compress::lzw::writer

```cpp
#include <sgcl/compress/lzw.h>   // or <sgcl/compress.h>

namespace sgcl::compress {
    class lzw {
    public:
        class writer;   // using families = sgcl::families<family::stream_writer>;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::compress::lzw::writer` is an [io writer](../../io/writer/README.md) that compresses what is written to it into another
writer, `out`: LZW codes of the order and the literal width given, as Go's `lzw.NewWriter`. What is written is coded
64 KB of input at a time and the codes are written to `out` as they come; [close](close.md) writes the end
code and leaves `out` open, as Go's does. LZW has no point to flush at short of the end.

A failure of `out`, a byte the literal width cannot hold, or a write after the close is kept for good: every write and
close after it gives that error at once and writes nothing, so a stream is written freely and checked once, at the close;
[last_error](last_error.md) holds it, and [reset](reset.md) clears it.

## Rules

- **A handle.** A writer is one word, a tracked word to the stream's state: a copy is the same writer, with one
  stream, one encoder and one error, so what both write goes into the one stream in the order written, and a
  [close](close.md) through one closes it for all ([operator==](operator_cmp.md) says whether two are one). A
  moved-from writer is the same writer, a move of the word being a copy. An `io::writer` made of one binds the state,
  so the handle may go first.
- **The empty handle.** A default-constructed writer holds none (`!w`): `operator bool` and `==` work on it, and every
  other operation, those of [io::mixin::writer](../../io/mixin/writer/README.md) included, throws `std::logic_error`
  ("sgcl::compress::lzw::writer: an operation on an empty handle (default-constructed)") at the call, an async form
  before its task is made; an `io::writer` made of it is an empty value. A writer is given to it by an assignment.
- **On a thread too**: a writer on a thread's stack may be written by `w.async_write(b).wait()` and closed by
  `w.async_close().wait()`, and by the blocking forms, in any mix: the task holds the writer's state, never the
  handle, so the worker that runs it writes nothing into that stack.
- One thread or task writes it at a time.
- Compressing is work for the processor, not a wait: the task's form works 64 KB of input at a time and lets the
  worker go between the pieces (a yield); only the writes of `out` wait ([The rules](../README.md#the-rules)).
- The destructor does not close: a stream not closed has no end code, which a reader reports as
  `errc::unexpected_end`.

## How it works

Making a writer makes one managed state, under a kilobyte, which holds `out` and the encoder, plain memory of its
table (64 KB). Each operation reaches the state through the handle's one word, its test for an empty handle one
comparison of that word with null; an async form hands the state to its task.

The codes of a piece of 64 KB of input wait in a plain buffer, which the write empties into `out`; a task's write
copies them into a managed block the writer keeps (1, 8 or 32 KB, the smallest that holds them, larger when a piece
needs more), whose slice the write of `out` holds, so it may run on the
[blocking pool](../../async/spawn_blocking.md).

The writer lets go of its encoder and its buffers at once when its work ends — at its [close](close.md), or at its first
error — and a [reset](reset.md) makes a new encoder. A writer dropped before then keeps them until the sweep collects
its state: what is managed and the encoder's plain memory alike, which the collector's trigger counts, so writers
dropped unclosed bring the cycle that collects them. 100 writers of 256 KB each, dropped without a close, peak at about
31 MB, where writers closed at the end of their scope peak at about 28 MB.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](lzw-writer.md) | a writer that holds none, a writer into `out`, of the order and the literal width given, or a copy that shares it |
| `(destructor)` | drops the handle; the stream is not closed, the state is left to the collector |
| `operator=` | the handle of another writer: both share its stream |

#### Operations

| Function | Description |
|---|---|
| [write, async_write](write.md) | compresses bytes into `out` |
| [close, async_close](close.md) | writes the end code; `out` stays open |
| [reset](reset.md) | a new stream into another writer, the encoder's table kept |

#### Observers

| Function | Description |
|---|---|
| [operator bool](operator_bool.md) | whether the handle holds a writer |
| [is_closed](is_closed.md) | checks whether the stream was closed |
| [last_error](last_error.md) | the first error the writer gave, kept |

#### From io::mixin::writer

| Function | Description |
|---|---|
| [write, async_write](../../io/mixin/writer/write.md) | writes a string, a text slice, a literal, a C string, a `std::string_view` or one byte |
| [copy_from, async_copy_from](../../io/mixin/writer/copy_from.md) | writes everything a reader gives, to its end |

## Non-member functions

| Function | Description |
|---|---|
| [operator==](operator_cmp.md) | whether two handles share one writer |

## Example

```cpp
#include <sgcl/compress.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::buffer sink;
    compress::lzw::writer w(sink, compress::lzw::order::msb, 8);
    w.write("TOBEORNOTTOBEORTOBEORNOT");
    if (auto done = w.close(); !done) {
        println("{}", done.error().message());
        return 1;
    }
    compress::lzw::reader r(sink, compress::lzw::order::msb, 8);
    println("{}", r.read_all_text().value_or(string()));
}
```

Output:

```text
TOBEORNOTTOBEORTOBEORNOT
```

## See also

- [lzw::reader](../lzw-reader/README.md): the other way
- [lzw::compress](../lzw/compress.md): the whole of the data at once
- [family::stream_writer](../family/stream_writer.md): the family it declares
- [sgcl::compress::lzw](../lzw/README.md)
