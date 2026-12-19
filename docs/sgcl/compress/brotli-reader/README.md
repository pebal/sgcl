[sgcl](../../README.md) › [compress](../README.md) › [brotli](../brotli/README.md)

# sgcl::compress::brotli::reader

```cpp
#include <sgcl/compress/brotli.h>   // or <sgcl/compress.h>

namespace sgcl::compress {
    class brotli {
    public:
        class reader;   // using families = sgcl::families<family::stream_reader>;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::compress::brotli::reader` is an [io reader](../../io/reader/README.md) of what the data read from another reader, `in`,
decompresses to: brotli data, every stream of it. Any reader's forms work on it (`read_all_text`, `copy_to`, an
`io::buffered_reader` over it for lines).

The reader decodes into a window of the stream's size and 256 KB more, which starts at 16 KB and grows with the data
decoded, doubling, up to that, and hands the bytes out from there; it stops between any two commands where its input
runs out, so a stream may arrive a byte at a time. A stream has no checksum: the RFC's checks (complete prefix codes,
distances within the data, the meta-blocks' lengths, padding of zeros) are what tells damage. The reader stops at the
stream's last meta-block and leaves what follows it. A stream's window is held against the limits' `max_memory` before
anything is taken. It reads its input a block at a time (1 KB first, then 8 KB and 32 KB after reads that fill them),
so it may take bytes past the end from its source. A failure is the error of the read that reaches it and of every
read after; [last_error](last_error.md) holds the whole of it, offset included, and a read gives it as an `io::error`
of the [compress category](../compress_category.md).

## Rules

- **A handle.** A reader is one word, a tracked word to the stream's state: a copy is the same reader, with one
  position, one decoder and one error, so what one copy reads the other does not, and a [close](close.md) through one
  closes it for all ([operator==](operator_cmp.md) says whether two are one). A moved-from reader is the same reader,
  a move of the word being a copy. An `io::reader` made of one (`io::reader in = r;`, an `io::buffered_reader` over
  it) binds the state, so the handle may go first.
- **The empty handle.** A default-constructed reader holds none (`!r`): `operator bool` and `==` work on it, and every
  other operation, those of [io::mixin::reader](../../io/mixin/reader/README.md) included, throws `std::logic_error`
  ("sgcl::compress::brotli::reader: an operation on an empty handle (default-constructed)") at the call, an async form
  before its task is made; an `io::reader` made of it is an empty value. A reader is given to it by an assignment.
- **On a thread too**: a reader on a thread's stack may be read by `r.async_read(b).wait()` and by [read](read.md), in
  any mix: the task holds the reader's state, never the handle, so the worker that runs it writes nothing into that
  stack.
- One thread or task reads it at a time.
- Decoding is work for the processor, not a wait: the task's form lets the worker go every 64 KB handed out (a yield),
  so that a read of it all does not starve the other tasks; only the reads of `in` wait ([The
  rules](../README.md#the-rules)).
- A stream has no limit of its own on the output: the program decides how much it reads, and
  [io::limit_reader](../../io/limit_reader/README.md) over the reader bounds it.
- [close](close.md) closes `in`, as `io::buffered_reader`'s close does, and lets go of the decoder and the buffers:
  every later read answers `io::errc::closed`.

## How it works

Making a reader makes one managed state, under a kilobyte, which holds `in` and the decoder, plain memory whose
buffers grow with the data as the description says; nothing is read until the first read. Each operation reaches the
state through the handle's one word, its test for an empty handle one comparison of that word with null; an async form
hands the state to its task.

The input is managed memory of the state, made by the first read and grown by rungs, each a whole block: 1 KB, 8 KB,
then 32 KB, a rung each time a read of `in` fills the room it was given (a read that returns less leaves the size as it
is; one that answers more than the room is taken at the room, never read past it). A reader of a short stream reads into
one block of 1 KB; a reader over a source that fills every room makes three blocks over its life, 1 + 8 + 32 KB, and
none after. A thread's read reads `in` into the input itself, a task's read into a slice that holds it, so the read of
`in` may run on the [blocking pool](../../async/spawn_blocking.md).

The reader lets go of its decoder and its input at once when its work ends — at the end of the data, at its first error,
at its [close](close.md) — and a [reset](reset.md) makes them again. A reader dropped before then keeps them until the
sweep collects its state: the input is managed memory and the decoder plain memory, and the collector's trigger counts
both, so readers dropped early bring the cycle that collects them. 400 readers of a megabyte of text, each dropped after
64 KB, peak at about 72 MB, where readers closed at the end of their scope peak at about 72 MB. [close](close.md) lets
go of all of it at once.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](brotli-reader.md) | a reader that holds none, a reader of `in`, or a copy that shares it |
| `(destructor)` | drops the handle; the state is left to the collector, `in` not closed |
| `operator=` | the handle of another reader: both share its stream |

#### Operations

| Function | Description |
|---|---|
| [read, async_read](read.md) | decompresses into a buffer |
| [close, async_close](close.md) | closes `in` |
| [reset](reset.md) | a new stream from another reader, the decoder's memory kept |

#### Observers

| Function | Description |
|---|---|
| [operator bool](operator_bool.md) | whether the handle holds a reader |
| [last_error](last_error.md) | the error of the data, kept |

#### From io::mixin::reader

| Function | Description |
|---|---|
| [read_full, async_read_full](../../io/mixin/reader/read_full.md) | fills the whole buffer |
| [read_all, async_read_all](../../io/mixin/reader/read_all.md) | everything to the end, as bytes |
| [read_all_text, async_read_all_text](../../io/mixin/reader/read_all_text.md) | everything to the end, as text |
| [copy_to, async_copy_to](../../io/mixin/reader/copy_to.md) | everything to the end, written to a writer |

## Non-member functions

| Function | Description |
|---|---|
| [operator==](operator_cmp.md) | whether two handles share one reader |

## Example

```cpp
#include <sgcl/compress.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto packed = compress::brotli::compress("first line\nsecond line\n");
    compress::brotli::reader r{io::buffer(packed)};
    io::buffered_reader lines(r);
    for (auto line : lines.lines()) {
        println("[{}]", line);
    }
}
```

Output:

```text
[first line]
[second line]
```

## See also

- [brotli::writer](../brotli-writer/README.md): the other way
- [brotli::decompress](../brotli/decompress.md): the whole of the data at once
- [io::reader](../../io/reader/README.md): what it is
- [family::stream_reader](../family/stream_reader.md): the family it declares
- [sgcl::compress::brotli](../brotli/README.md)
