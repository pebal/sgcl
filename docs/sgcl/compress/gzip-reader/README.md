[sgcl](../../README.md) › [compress](../README.md) › [gzip](../gzip/README.md)

# sgcl::compress::gzip::reader

```cpp
#include <sgcl/compress/gzip.h>   // or <sgcl/compress.h>

namespace sgcl::compress {
    class gzip {
    public:
        class reader;   // using families = sgcl::families<family::stream_reader>;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::compress::gzip::reader` is an [io reader](../../io/reader/README.md) of what the data read from another reader,
`in`, decompresses to: gzip (RFC 1952): a header, DEFLATE, then the CRC-32 and the length of the data. It is Go's
`gzip.NewReader`. The data is read into an input buffer and decoded into a window that grows with what it decodes
(1 KB first, doubling) to 64 KB, whose first half is the history the back references reach, and the decoded bytes go
from the window to the caller; any reader's forms work on it (`read_all_text`, `copy_to`, an `io::buffered_reader`
over it for lines).

Several members one after another are one stream: `cat a.gz b.gz > c.gz` is valid gzip, and the reader gives both
parts one after another, as gunzip and Go do. Bytes after the last member that are not another one are
`errc::invalid_header` (fewer than a header's ten bytes, `errc::unexpected_end`), as in Go. Constructed with
`gzip::single_member`, it stops after the first member; it reads its input a block at a time (1 KB, 8 KB, then 16 KB),
so a format that keeps other data after the member gives the reader only the member's part
([io::limit_reader](../../io/limit_reader/README.md)). Each member's header is checked (`errc::invalid_header`; a
header CRC-16, when there is one, `errc::checksum`; a method other than deflate `errc::unsupported`; a header past
1 MiB `errc::too_large`), the data as it is decoded (`errc::corrupt`), and the CRC-32 and the length of the trailer
(`errc::checksum`, `errc::corrupt`), at the read that reaches each. The header's strings are taken as they are when
they are UTF-8 (gzip(1) writes a file's name so) and converted from ISO 8859-1, the format's own, when they are not
([header](header.md)). A failure is the error of the read that reaches it and of every read after;
[last_error](last_error.md) holds the whole of it, offset included, and a read gives it as an `io::error` of the
[compress category](../compress_category.md).

## Rules

- **A handle.** A reader is one word, a tracked word to the stream's state: a copy is the same reader, with one
  position, one decoder and one error, so what one copy reads the other does not, and a [close](close.md) through one
  closes it for all ([operator==](operator_cmp.md) says whether two are one). A moved-from reader is the same reader,
  a move of the word being a copy. An `io::reader` made of one (`io::reader in = r;`, an `io::buffered_reader` over
  it) binds the state, so the handle may go first.
- **The empty handle.** A default-constructed reader holds none (`!r`): `operator bool` and `==` work on it, and every
  other operation, those of [io::mixin::reader](../../io/mixin/reader/README.md) included, throws `std::logic_error`
  ("sgcl::compress::gzip::reader: an operation on an empty handle (default-constructed)") at the call, an async form
  before its task is made; an `io::reader` made of it is an empty value. A reader is given to it by an assignment.
- **On a thread too**: a reader on a thread's stack may be read by `r.async_read(b).wait()` and by [read](read.md), in
  any mix: the task holds the reader's state, never the handle, so the worker that runs it writes nothing into that
  stack.
- One thread or task reads it at a time.
- Decoding is work for the processor, not a wait: the task's form lets the worker go every 64 KB handed out (a
  yield), so that a read of it all does not starve the other tasks; only the reads of `in` wait
  ([The rules](../README.md#the-rules)).
- A stream has no limit of its own: the program decides how much it reads, and
  [io::limit_reader](../../io/limit_reader/README.md) over the reader bounds it.
- [close](close.md) closes `in`, as `io::buffered_reader`'s close does, and lets go of the decoder and the buffers:
  every later read answers `io::errc::closed`.

## How it works

Making a reader makes one managed state, under a kilobyte, which holds `in`, the decoder (about 14 KB of plain memory)
and a window of 1 KB; nothing is read until the first read. Each operation reaches the state through the handle's one
word, its test for an empty handle one comparison of that word with null; an async form hands the state to its task.

The input is managed memory of the state, made by the first read and grown by rungs, each a whole block: 1 KB, 8 KB,
then 16 KB, a rung each time a read of `in` fills the room it was given (a read that returns less leaves the size as it
is; one that answers more than the room is taken at the room, never read past it). A reader of a short stream, a message
of a few hundred bytes, reads into one block of 1 KB; a reader over a source that fills every room makes three blocks
over its life, 1 + 8 + 16 KB, and none after. The window starts at 1 KB and doubles as the reader decodes, to 64 KB and
the room a match needs past it, so a read near the start of a stream may return fewer bytes than it asked for, where the
window's decoded bytes end; a read never returns more than `out` holds, and
[read_full](../../io/mixin/reader/read_full.md) fills the whole of it. A thread's read reads `in` into the input itself,
a task's read into a slice that holds it, so the read of `in` may run on the [blocking
pool](../../async/spawn_blocking.md).

The reader lets go of its decoder, its window and its input at once when its work ends — at the end of the data, at its
first error, at its [close](close.md) — and a [reset](reset.md) makes them again. A reader dropped before then keeps
them until the sweep collects its state: the window and the input are managed memory and the decoder plain memory, and
the collector's trigger counts both, so readers dropped early bring the cycle that collects them. 400 readers of a
megabyte of text, each dropped after 64 KB, peak at about 36 MB, where readers closed at the end of their scope peak at
about 35 MB. [close](close.md) lets go of all of it at once.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](gzip-reader.md) | a reader that holds none, a reader of `in`, of every member or of the first, or a copy that shares it |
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
| [header, async_header](header.md) | the header of the member being read |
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
    auto packed = compress::gzip::compress("first line\nsecond line\n");
    compress::gzip::reader r{io::buffer(packed)};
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

- [gzip::writer](../gzip-writer/README.md): the other way
- [gzip::decompress](../gzip/decompress.md): the whole of the data at once
- [io::reader](../../io/reader/README.md): what it is
- [family::stream_reader](../family/stream_reader.md): the family it declares
- [sgcl::compress::gzip](../gzip/README.md)
