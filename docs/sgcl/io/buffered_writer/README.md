[sgcl](../../README.md) › [io](../README.md)

# sgcl::io::buffered_writer

```cpp
#include <sgcl/io/buffered.h>   // or <sgcl/io.h>

namespace sgcl::io {
    class buffered_writer : public mixin::writer<buffered_writer> {
    public:
        using families = sgcl::families<family::closer, family::writer>;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`io::buffered_writer` is a writer with a buffer in front of any other, Go's `bufio.Writer`: a write fills a block of
`config::io_buffer_size` (8 KB), and the block is written to the stream underneath when it is full, so that many
small writes cost one write of the stream per 8 KB. [flush](flush.md) writes what the block holds;
[close](close.md) flushes and closes the stream underneath.

It is a handle of one word, a `tracked_ptr` to the writer's state (its block, the error it keeps), made by the
constructor over any stream held as an [io::writer](../writer/README.md): `io::buffered_writer out(io::stdout);`, over a
[file](../file/README.md), a [buffer](../buffer/README.md), a connection; an empty one (a default-constructed value or file) is
refused at the call with `std::invalid_argument`. Copies share the state. Every error it gives is kept as its
first, and every operation after it gives that error at once and writes nothing, so a buffered writer is written
freely and checked once, at the close: what Go's `bufio.Writer` does with its sticky error. `std` buffers inside an
`std::ostream`'s `streambuf` and reports through its state flags; the destructor of a `std::ofstream` flushes, and
this one's does not.

## Rules

- The destructor does not flush: it runs on the collector's thread, after the sweep that finds the writer dead, and
  could report nothing, so what is not flushed is lost, as with `bufio.Writer`. A buffered writer is flushed or
  closed when done.
- Every error the writer gives is kept as its first: a failure of the stream underneath, or a write after the close.
  Every write and flush after it gives that error at once and writes nothing; `close()` gives it too, after closing
  the stream all the same, and so does every later `close()`. [last_error](last_error.md) holds it.
  Whoever wants to react earlier checks the result of a single `write` or `flush`.
- A copy is the same writer: one block, one kept error; passed by value into a task, the copy keeps the writer alive for
  as long as the task runs.
- A default-constructed writer holds no state (`!w`), nor does a copy of one: `operator bool` and `==` work on it, and
  every other operation throws `std::logic_error` at the call, an async form before its task is made.
- The block is plain memory the writer owns while it is written from the calling thread: nothing hands out a
  slice of it, and a write of it is over when the call returns. It is counted plain memory, which the collector's
  trigger counts as it counts managed pages, so writers let go of unclosed bring the collection that takes their
  blocks; `close()` and the first error give it back at once, as nothing reads it after them. The first async
  operation moves it into a managed block, once for the writer's life: a write of a task may run on the blocking pool
  and outlive the frame of a task let go of, so the slice it is given holds the block.
- One thread or task at a time on one writer.

## How it works

Every operation reaches the state through the handle's one word, and its test for an empty handle is one comparison of
that word with null, on the word the call loads anyway. The throw is a call out of line, which an operation on a
handle that holds a writer never makes: measured on [write](write.md) of 16 bytes, which
is not slower for the test.

A [write](write.md) whose bytes fit in what is left of the block, with no error kept and the writer open, is one copy
into the block, inline in the program; any other goes to the library, which fills and writes the block in turn.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](buffered_writer.md) | makes a writer over a stream, or an empty handle |
| `(destructor)` | lets go of the state; nothing is flushed |

#### Writing

| Function | Description |
|---|---|
| [write, async_write](write.md) | writes bytes into the block |
| [flush, async_flush](flush.md) | writes what the block holds to the stream |

#### Closing

| Function | Description |
|---|---|
| [close, async_close](close.md) | flushes and closes the stream underneath |
| [is_closed](is_closed.md) | checks whether the writer was closed |

#### Observers

| Function | Description |
|---|---|
| [buffered](buffered.md) | the number of bytes in the block, not yet written |
| [available](available.md) | the room left in the block |
| [last_error](last_error.md) | the first error given, kept |
| [underlying](underlying.md) | the stream underneath |
| [operator bool](operator_bool.md) | checks whether the handle holds a writer |

#### From io::mixin::writer

The rest of a writer over `write` ([mixin::writer](../mixin/writer/README.md)), brought back beside the writer's own `write`.

| Function | Description |
|---|---|
| [write, async_write](../mixin/writer/write.md) | writes text or one byte |
| [copy_from, async_copy_from](../mixin/writer/copy_from.md) | writes everything a reader gives, to its end |

## Non-member functions

| Function | Description |
|---|---|
| [operator==](operator_cmp.md) | checks whether two handles are the same writer |

## Complexity

A write copies its bytes into the block; the stream underneath is written once per 8 KB, and a part of at least a
block's size written to an empty block goes to the stream directly, with no copy.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::buffer out;
    io::buffered_writer w(out);
    for (int i : {1, 2, 3}) {
        w.write(to_string(i));
        w.write(byte(' '));
    }
    println("{} buffered, {} written", w.buffered(), out.size());

    if (auto closed = w.close(); !closed) {
        eprintln("{}", closed.error().message());
    }
    println("[{}]", out.text());
}
```

Output:

```text
6 buffered, 0 written
[1 2 3 ]
```

## See also

- [buffered_reader](../buffered_reader/README.md): the same in front of a reader
- [io::writer](../writer/README.md): what the writer is made over
- [print](../print.md): formatted text on any writer
- `tests/io/buffered.cpp`: the writer's block, the kept error, the async forms
