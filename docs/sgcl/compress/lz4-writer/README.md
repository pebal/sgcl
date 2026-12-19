[sgcl](../../README.md) › [compress](../README.md) › [lz4](../lz4/README.md)

# sgcl::compress::lz4::writer

```cpp
#include <sgcl/compress/lz4.h>   // or <sgcl/compress.h>

namespace sgcl::compress {
    class lz4 {
    public:
        class writer;   // using families = sgcl::families<family::stream_writer>;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::compress::lz4::writer` is an [io writer](../../io/writer/README.md) that compresses what is written to it into another
writer, `out`: the LZ4 frame format: blocks of the options' size, each compressed on its own or against the 64 KB before it, with XXH32 checksums. [close](close.md) writes the rest and the end of the stream and leaves `out` open.

The writer gathers what is written into a block of the options' size (4 MB unless told) and compresses it when the
block is full, at a [flush](flush.md) and at the [close](close.md); a block that would not shrink goes as it is. The
memory is the block, a window of 64 KB before it and the tables of the level (16 KB for the fast levels, 256 KB for
the others); the block grows with the data, doubling, so that a short stream's block is short.

Every error the writer gives is kept as its first: a failure of `out`, options out of range, a write after the close.
Every write, flush and close after it gives that error at once and writes nothing, so a stream is written freely and
checked once, at the close; [last_error](last_error.md) holds it, and [reset](reset.md) clears it.

## Rules

- **A handle.** A writer is one word, a tracked word to the stream's state: a copy is the same writer, with one
  stream, one encoder and one error, so what both write goes into the one stream in the order written, and a
  [close](close.md) through one closes it for all ([operator==](operator_cmp.md) says whether two are one). A
  moved-from writer is the same writer, a move of the word being a copy. An `io::writer` made of one binds the state,
  so the handle may go first.
- **The empty handle.** A default-constructed writer holds none (`!w`): `operator bool` and `==` work on it, and every
  other operation, those of [io::mixin::writer](../../io/mixin/writer/README.md) included, throws `std::logic_error`
  ("sgcl::compress::lz4::writer: an operation on an empty handle (default-constructed)") at the call, an async form
  before its task is made; an `io::writer` made of it is an empty value. A writer is given to it by an assignment.
- **On a thread too**: a writer on a thread's stack may be written by `w.async_write(b).wait()` and closed by
  `w.async_close().wait()`, and by the blocking forms, in any mix: the task holds the writer's state, never the
  handle, so the worker that runs it writes nothing into that stack.
- One thread or task writes it at a time.
- Compressing is work for the processor, not a wait: the task's forms work in portions of 64 KB of input and let
  the worker go between them (a yield), so that a large write does not starve the other tasks; only the writes of
  `out` wait ([The rules](../README.md#the-rules)).
- Options out of range (a block size that is not one of the four) are the program's mistake, which the writer reports at its first write as
  `errc::invalid_argument`, kept as its first error.
- The destructor does not close: a stream not closed has no end, which a reader reports as
  `errc::unexpected_end`.

## How it works

Making a writer makes one managed state, under a kilobyte, which holds `out`, the options and the encoder, plain
memory that grows with the data as the description says. Each operation reaches the state through the handle's one
word, its test for an empty handle one comparison of that word with null; an async form hands the state to its task.

What the encoder makes goes into a managed block of the state, 1, 8 or 32 KB and doubling past that, kept from one
write to the next, and is written to `out` from there, with no copy: a task's write of `out` takes a slice that holds
the block, so it may run on the [blocking pool](../../async/spawn_blocking.md).

The writer lets go of its encoder and its block at once when its work ends — at its [close](close.md), or at its first
error — and a [reset](reset.md) makes a new encoder. A writer dropped before then keeps them until the sweep collects
its state: what is managed and the encoder's plain memory alike, which the collector's trigger counts, so writers
dropped unclosed bring the cycle that collects them. 100 writers of 256 KB each, dropped without a close, peak at about
33 MB, where writers closed at the end of their scope peak at about 33 MB.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](lz4-writer.md) | a writer that holds none, a writer into `out`, with the default options or the ones given, or a copy that shares it |
| `(destructor)` | drops the handle; the stream is not closed, the state is left to the collector |
| `operator=` | the handle of another writer: both share its stream |

#### Operations

| Function | Description |
|---|---|
| [write, async_write](write.md) | compresses bytes into `out` |
| [flush, async_flush](flush.md) | writes everything so far, decodable at once |
| [close, async_close](close.md) | writes the rest and the end of the stream; `out` stays open |
| [reset](reset.md) | a new stream into another writer, the memory kept |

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
    string text = "the same words, the same words, the same words again";
    io::buffer sink;
    compress::lz4::writer w(sink);
    w.write(text);
    w.write(text);
    if (auto done = w.close(); !done) {  // the first error of any write, kept
        println("{}", done.error().message());
        return 1;
    }
    compress::lz4::reader r(sink);
    println("{}", r.read_all_text()->size());
}
```

Output:

```text
104
```

## See also

- [lz4::reader](../lz4-reader/README.md): the other way
- [lz4::compress](../lz4/compress.md): the whole of the data at once
- [lz4::options](../lz4-options.md)
- [family::stream_writer](../family/stream_writer.md): the family it declares
- [sgcl::compress::lz4](../lz4/README.md)
