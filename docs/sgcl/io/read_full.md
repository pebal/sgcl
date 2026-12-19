[sgcl](../README.md) › [io](README.md)

# sgcl::io::read_full, async_read_full

```cpp
#include <sgcl/io/functions.h>   // or <sgcl/io.h>

namespace sgcl::io {
    expected<size_t, error> read_full(const reader& r, span<byte> buffer);                 // (1)
    async::task<expected<size_t, error>> async_read_full(reader r, slice<byte> buffer);    // (2)
}
```

Fills the whole of `buffer` from the stream `r`, reading as many times as it takes: a stream may give fewer bytes
than asked at each read, a socket or a pipe what has come so far. Go's `io.ReadFull`, its two ends told apart as
there: the stream ending before the first byte is the end of the stream, a result of 0 as a read's (Go's `io.EOF`),
which a loop over records of a fixed size ends on; ending part way is the error `errc::unexpected_eof`, which
carries the number of bytes read (Go's `io.ErrUnexpectedEOF` beside `n`).

1. Reads on the calling thread, with the stream's `read`.
2. The same for a task, with the stream's `async_read`, or the class's own `async_read_full` where it has one: the
   task gives its worker back while it waits, and holds the value for its life, so its owner keeps the stream.

`r` is the value [reader](reader/README.md): a stream of the library, a class of the program's with the line and
the method held by a `tracked_ptr`, a callable of the same shape, a temporary, `io::stdin`, each converted at the
call; an lvalue of a plain object does not convert. The body is compiled once in the library, whatever the stream:
it is [reader::read_full](reader/read_full.md). A class that derives [mixin::reader](mixin/reader/README.md) has the
same by name, [r.read_full(buffer)](mixin/reader/read_full.md).

## How it works

Over a stream with a `read` of its own, (1) reads into `buffer` where it lies, as many times as the stream needs,
and allocates nothing. Over a class with `async_read` alone, or one of the library's wrappers over such a stream —
`limit_reader`, `tee_reader`, `transform_reader` and `multi_reader`, whose `read` hands the caller's memory on to it
— it does not loop over the [bounce](reader/read.md#how-it-works), which would take a block for every read: it takes
one managed block of up to 1 MB for the whole call (`buffer`'s size, rounded up to 8 or 32 KB under them), fills it
with the stream's `async_read_full` (the class's own where it has one) a part at a time — one task spawned and waited for on the calling thread a
megabyte — and copies each part into `buffer`: the buffer and at most 1 MB beside it, every byte copied once. A
stream that ends part way leaves the bytes of the whole call at the front of `buffer`, their number in the error's
`count()`, and the rest of `buffer` untouched. (2) reads into the slice where it lies, with the stream's
`async_read`; a class with an `async_read_full` of its own reads with that, as a
[connection](../net/connection/read_full.md#how-it-works) does: one task for the whole call, under its read lock.

A [buffered_reader](buffered_reader/README.md) has a `read_full` of its own, which the value calls: a record its
block holds is one copy out of the block, and over such a stream it takes the path above, from the bytes it held on,
only for a rest of 8 KB or more, a smaller rest by refills of its block ([its read_full](buffered_reader/read_full.md)).
The four wrappers ask with the size of the request, a `limit_reader`'s cut to what remains: over a `buffered_reader`
over such a stream, a request under 8 KB loops over the reader's `read`, a copy out of its block or a refill of it,
and one of 8 KB or more takes the path above, its parts filled by the reader's `async_read`, which gives what the
reader holds first and then hands a room of 8 KB or more straight to the stream, and fills a smaller room from the
reader's own 8 KB block, one copy more for those bytes.

## Parameters

| Parameter | Description |
|---|---|
| `r` | the stream to read |
| `buffer` | the bytes to fill, all of them: (1) the caller's memory, any contiguous bytes (an array on the stack, a `vector<byte>`, a `std::vector`, a slice), nothing of it kept once the call returns; (2) a slice, which the task holds, and its owner with it, until it ends |

## Return value

`buffer.size()`; 0 when the stream ends before the first byte, or when `buffer` is empty. Or the error:

- `errc::unexpected_eof` (`is_eof()`) when the stream ends part way: the bytes read until then are at the front of
  `buffer`, and their number is the error's [count](error/count.md);
- the error of a read of `r`, as it gave it.

## Complexity

Linear in `buffer.size()`; the number of reads is the stream's, and over a class with `async_read` alone one task a
megabyte.

## Exceptions

- (1–2) `std::logic_error` when `r` is empty (default-constructed); (2) throws it at the call, before a task is made.
- (1) What the read of `r` throws; over a class with `async_read` alone, what its task throws, rethrown by the wait.
  The function is not declared noexcept, since the class behind a value may throw.
- (2) What a read throws is the task's: its `co_await` rethrows it.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::buffer records("ab12cd34");  // records of four bytes
    vector<byte> record(4);
    for (;;) {
        auto n = io::read_full(records, record).value();
        if (n == 0) {
            break;
        }
        println("{} bytes: {}", n, string(record));
    }

    io::buffer cut("ef");  // a record cut short
    auto short_one = io::async_read_full(cut, record).wait();
    println("{}, {} bytes read", short_one.error().message(), short_one.error().count());
}
```

Output:

```text
4 bytes: ab12
4 bytes: cd34
read: unexpected end of stream, 2 bytes read
```

## See also

- [read_all](read_all.md): everything to the end of the stream
- [reader::read_full](reader/read_full.md): the same as a member of the value;
  [mixin::reader::read_full](mixin/reader/read_full.md): by name on a class
- [family::reader](family/reader.md): what `r` may be
- [errc](errc.md): `unexpected_eof`
- [error::count](error/count.md): the bytes read before the end
