[sgcl](../README.md) › [io](README.md)

# sgcl::io::read_all, async_read_all

```cpp
#include <sgcl/io/functions.h>   // or <sgcl/io.h>

namespace sgcl::io {
    expected<vector<byte>, error> read_all(const reader& r);                // (1)
    async::task<expected<vector<byte>, error>> async_read_all(reader r);    // (2)
}
```

Reads the stream `r` to its end and returns its bytes, as Go's `io.ReadAll`.

1. Reads on the calling thread, with the stream's `read`. The bytes are gathered in unmanaged memory, grown by
   doubling from io's block size, `config::io_buffer_size` (8 KB), and copied once at the end into a
   `vector<byte>` of exactly their size: one managed allocation, the result. The steps of the growth are scratch
   the collector never sees. Over a class with `async_read` alone, or one of the library's wrappers over such a
   stream — `limit_reader`, `tee_reader`, `transform_reader` and `multi_reader`, whose `read` hands the caller's
   memory on to it, and `buffered_reader`, whose `read` refills its own block from it — it does not loop over the
   [bounce](reader/read.md#how-it-works), which would take a block for every read: it runs (2) once, the class's
   own `async_read_all` where it has one, and waits for it on the calling thread — the blocks of (2) and one copy
   into the result, about twice the stream's bytes at the peak. Through a `buffered_reader` the blocks of (2) are
   filled by the reader's `async_read`, which gives what the reader holds first and then hands a room of 8 KB or
   more straight to the stream, and fills a smaller room, at the end of a block, from the reader's own 8 KB block,
   one copy more for those bytes: the stream is given the blocks of (2), and the reader's 8 KB block only for a room
   under 8 KB.
2. The same for a task, with the stream's `async_read`. Its reads go into managed blocks, `config::io_buffer_size`
   first, then blocks of `config::io_copy_buffer_size` (32 KB) for a stream that proves longer, each filled before
   the next is made, and at the end they are copied once into the result and dropped: for 100 KB, 8 + 3 × 32 KB of
   blocks, where a vector grown by doubling would have left 8 + 16 + 32 + 64 + 128. A read of a task may run on the
   blocking pool, and the slice it is given holds its block: a task let go of meanwhile frees nothing the pool writes
   into. The task holds the value for its life, so its owner keeps the stream.

`r` is the value [reader](reader/README.md), to which a stream of the library, a `tracked_ptr`, a temporary, a
callable and `io::stdin` convert at the call; the body is compiled once in the library, and the value's table calls
the class's own `read_all` where the class declares one itself (a [net::connection](../net/connection/README.md)
serves its line buffer first). A class that derives [mixin::reader](mixin/reader/README.md) has the same by name,
[r.read_all()](mixin/reader/read_all.md); [read_all_text](read_all_text.md) gives the bytes as a `string`.

## Parameters

| Parameter | Description |
|---|---|
| `r` | the stream to read |

## Return value

The bytes of the stream from its position to its end, an empty vector for a stream at its end, or the error of a
read of `r`, as it gave it; the bytes read before it are dropped.

## Complexity

Linear in the number of bytes read.

## Exceptions

- (1–2) `std::logic_error` when `r` is empty (default-constructed); (2) throws it at the call, before a task is made.
- (1) What the read of `r` throws; over a class with `async_read` alone, what its task throws, rethrown by the wait.
  The function is not declared noexcept, since the class behind a value may throw.
- (2) What a read throws is the task's: its `co_await` rethrows it.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto bytes = io::read_all(io::buffer("hello"));
    println("{} bytes: {}", bytes->size(), string(*bytes));

    io::buffer long_one(string("x").repeat(100000));
    auto more = io::async_read_all(long_one).wait();
    println("{} bytes, {} left", more->size(), long_one.size());
}
```

Output:

```text
5 bytes: hello
100000 bytes, 0 left
```

## See also

- [read_all_text](read_all_text.md): the same as a `string`
- [read_full](read_full.md): a buffer's worth, all of it
- [reader::read_all](reader/read_all.md): the same as a member of the value;
  [mixin::reader::read_all](mixin/reader/read_all.md): by name on a class
- [read_file](read_file.md): a whole file by its path
