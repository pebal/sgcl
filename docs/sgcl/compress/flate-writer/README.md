[sgcl](../../README.md) › [compress](../README.md) › [flate](../flate/README.md)

# sgcl::compress::flate::writer

```cpp
#include <sgcl/compress/flate.h>   // or <sgcl/compress.h>

namespace sgcl::compress {
    class flate {
    public:
        class writer;   // using families = sgcl::families<family::stream_writer>;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::compress::flate::writer` is an [io writer](../../io/writer/README.md) that compresses what is written to it into another
writer, `out`: DEFLATE (RFC 1951) with nothing around it. It is Go's `flate.NewWriter`. What is written is compressed in
pieces of 64 KB of input, and what the pieces make is written to `out` as it comes, so the output comes some way behind
the input; the encoder's tables are made when the first 96 KB are in or at the close, their hashes no wider than a
shorter stream needs, so that a short stream costs what it holds (at a flush before that, for twice the data so far,
made again for twice the data whenever it passes them). [flush](flush.md) makes everything
written so far decodable at once, and
[close](close.md) writes the last block and leaves `out` open, for a format or a protocol that goes on
after it (a zip entry, an HTTP body).

Every error the writer gives is kept as its first: a failure of `out`, a write or a flush after the close. Every write,
flush and close after it gives that error at once and writes nothing, so a stream is written freely and checked once, at
the close; [last_error](last_error.md) holds it, and [reset](reset.md) clears it with the rest
of the stream.

## Rules

- **A handle.** A writer is one word, a tracked word to the stream's state: a copy is the same writer, with one
  stream, one encoder and one error, so what both write goes into the one stream in the order written, and a
  [close](close.md) through one closes it for all ([operator==](operator_cmp.md) says whether two are one). A
  moved-from writer is the same writer, a move of the word being a copy. An `io::writer` made of one binds the state,
  so the handle may go first.
- **The empty handle.** A default-constructed writer holds none (`!w`): `operator bool` and `==` work on it, and every
  other operation, those of [io::mixin::writer](../../io/mixin/writer/README.md) included, throws `std::logic_error`
  ("sgcl::compress::flate::writer: an operation on an empty handle (default-constructed)") at the call, an async form
  before its task is made; an `io::writer` made of it is an empty value. A writer is given to it by an assignment.
- **On a thread too**: a writer on a thread's stack may be written by `w.async_write(b).wait()` and closed by
  `w.async_close().wait()`, and by the blocking forms, in any mix: the task holds the writer's state, never the
  handle, so the worker that runs it writes nothing into that stack.
- One thread or task writes it at a time.
- Compressing is work for the processor, not a wait: the task's forms do it on the worker and let it go between
  the pieces of 64 KB (a yield), so that a large write does not starve the other tasks; only the writes of `out`
  wait ([The rules](../README.md#the-rules)).
- The destructor does not close: a stream not closed ends without its last block, which a reader reports as
  `errc::unexpected_end`.
- A dictionary given in the [options](../flate-options.md) is copied: the bytes need live only through the constructor. Of
  a dictionary longer than the window, its last 32 KB are the history; at level 0 nothing is matched and the dictionary
  is not used.

## How it works

Making a writer makes one managed state, under a kilobyte, which holds `out`, the options (the dictionary copied,
managed too) and an encoder: the thread keeps the encoder of the last stream of a level it closed, and a writer of that
level takes it, else a new one is made. Its window, hash heads, hash chains and symbol lists, about 0.9 MB at level 6,
are managed memory, and only its counters, 1.5 KB, are plain. The encoder the thread keeps for its streams is not
the one its one-shot [compress](../flate/compress.md) keeps: a thread that uses both forms keeps two, about 1.8 MB at
level 6, and each form takes its own, so the tables of one stream after another lie in the same pages. Each operation reaches the state through the handle's one word, its test for an empty handle one comparison of
that word with null; an async form hands the state to its task.

What the encoder makes goes into a managed block of the state, 1, 8 or 32 KB and doubling past that, kept from one write
to the next, and is written to `out` from there, with no copy: a task's write of `out` takes a slice that holds the
block, so it may run on the [blocking pool](../../async/spawn_blocking.md).

The writer lets go of its encoder and its block at once when its work ends — at its [close](close.md), or at its first
error —, the encoder going back to the thread for the next writer of its level, and a [reset](reset.md) takes one again.
A writer dropped before then keeps them until the sweep collects its state, and the collector's trigger counts them, the
encoder's tables with the block: 100 writers of 256 KB each, dropped without a flush or a close, peak at 32 to 34 MB,
where they peaked at 50 to 65 MB while the tables were plain memory, which the trigger does not count.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](flate-writer.md) | a writer that holds none, a writer into `out`, with the default options or the ones given, or a copy that shares it |
| `(destructor)` | drops the handle; the stream is not closed, the state is left to the collector |
| `operator=` | the handle of another writer: both share its stream |

#### Operations

| Function | Description |
|---|---|
| [write, async_write](write.md) | compresses bytes into `out` |
| [flush, async_flush](flush.md) | makes everything written so far decodable (a sync flush) |
| [close, async_close](close.md) | writes the last block; `out` stays open |
| [reset](reset.md) | a new stream into another writer, the encoder's memory kept |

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
    compress::flate::writer w(sink, {.level = 9});
    w.write("one line\n");
    w.write("another line\n");
    if (auto done = w.close(); !done) {  // the first error of any write, kept
        println("{}", done.error().message());
        return 1;
    }
    compress::flate::reader r(sink);
    print("{}", r.read_all_text().value_or(string()));
}
```

Output:

```text
one line
another line
```

## See also

- [flate::reader](../flate-reader/README.md): the other way
- [flate::compress](../flate/compress.md): the whole of the data at once
- [io::writer](../../io/writer/README.md): what it is
- [family::stream_writer](../family/stream_writer.md): the family it declares
- [sgcl::compress::flate](../flate/README.md)
