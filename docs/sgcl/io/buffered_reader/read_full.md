[sgcl](../../README.md) › [io](../README.md) › [buffered_reader](README.md)

# sgcl::io::buffered_reader::read_full

```cpp
expected<size_t, error> read_full(span<byte> out) const;
```

Fills the whole of `out`: from the block first, then from the stream underneath, reading as many times as it takes,
as Go's `io.ReadFull` over a `bufio.Reader`. The stream ending before the first byte is the end of the stream, 0;
ending part way is `errc::unexpected_eof`, the bytes read until then at the front of `out` and their number the
error's [count](../error/count.md). It is the reader's own and hides the one of
[mixin::reader](../mixin/reader/read_full.md); a value made of the reader, [io::reader](../reader/README.md), calls it
too, and so does [io::read_full](../read_full.md) over that value. The form for a task, `async_read_full`, is the
provider's, over the reader's [async_read](read.md).

## How it works

A record the block holds whole, the common call (a header, a length, a record of a few bytes), is one copy out of
the block: no read of the stream, no task, no allocation. A call the block cannot serve whole copies what the block
holds first and then reads the rest:

- over a stream with a `read` of its own, straight into `out` while 8 KB or more is left, and by refills of the
  block below that, each copied out, as [read](read.md) does: no allocation;
- over a stream that gives only `async_read`, directly or through one of the library's wrappers, a rest under 8 KB
  by refills of the block, each one task spawned and waited for on the calling thread, with no block beside the
  reader's own; a rest of 8 KB or more through one managed block of up to 1 MB for the rest of the call, which the
  stream's `async_read_full` fills a chunk at a time, one task spawned and waited for a chunk, each chunk copied into
  `out` ([io::read_full](../read_full.md#how-it-works)): the stream reads into the chunk itself, not into the reader's
  block.

Records of a few bytes over such a stream cost one task a refill, a refill a piece the stream gives, at most 8 KB,
and nothing per call. A wrapper over the reader (`limit_reader`, `tee_reader`, `transform_reader`, `multi_reader`)
has the provider's `read_full`, which loops over the reader's [read](read.md) for a request under 8 KB, the same copy
or refill ([buffered_reader](README.md#how-it-works)).

## Parameters

| Parameter | Description |
|---|---|
| `out` | the bytes to fill, all of them: the caller's memory, any contiguous bytes (an array on the stack, a `vector<byte>`, a `std::vector`, a slice), nothing of it kept once the call returns |

## Return value

`out.size()`; 0 when the stream ends before the first byte, or when `out` is empty. Or the error:
`errc::unexpected_eof` (`is_eof()`) when the stream ends part way, the bytes read until then, those of the block
among them, at the front of `out` and their number the error's [count](../error/count.md); the error of a read of
the stream, as it gave it.

## Complexity

Linear in `out.size()`. No read of the stream when the block holds `out` whole; else the reads the stream takes, and
over a stream that gives only `async_read` one task a refill, or one task a megabyte for a rest of 8 KB or more.

## Exceptions

- `std::logic_error` when the handle is empty (default-constructed).
- What the read of the stream underneath throws: a [file](../file/read.md)'s `std::system_error` when the reactor's
  thread cannot be started; over a stream that gives only `async_read`, what its task throws, rethrown by the wait.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::buffered_reader in(io::buffer("ab12cd34ef"));  // records of four bytes, the last cut short
    array<byte, 4> record;
    println("{}", in.read_full(record).value());
    println("{}, {} left in the block", string(record), in.buffered());
    in.read_full(record);  // a copy out of the block
    println("{}", string(record));

    auto cut = in.read_full(record);
    println("{}, {} bytes read", cut.error().message(), cut.error().count());
    println("{}", in.read_full(record).value());  // the end of the stream
}
```

Output:

```text
4
ab12, 6 left in the block
cd34
read: unexpected end of stream, 2 bytes read
0
```

## See also

- [read, async_read](read.md): what the block holds, at most one read of the stream a call
- [peek](peek.md): the next bytes, not consumed
- [mixin::reader::read_full](../mixin/reader/read_full.md): `async_read_full`, the form for a task
- [io::read_full](../read_full.md): the same over any stream
- [sgcl::io::buffered_reader](README.md)
