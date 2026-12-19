[sgcl](../../README.md) › [io](../README.md) › [reader](README.md)

# sgcl::io::reader::read_full, async_read_full

```cpp
expected<size_t, error> read_full(span<byte> buffer) const;                               // (1)
async::task<expected<size_t, error>> async_read_full(const slice<byte>& buffer) const;    // (2)
```

Fills the whole of `buffer` from the stream, reading as many times as it takes: [io::read_full](../read_full.md),
whose body this is, over this stream; the class's own `read_full` and `async_read_full` where it declares them
itself (a [connection](../../net/connection/read_full.md)'s `async_read_full`). The stream ending before the first
byte is the end of the stream, 0; ending part way is `errc::unexpected_eof`, the bytes read until then at the front
of `buffer` and their number the error's [count](../error/count.md). Both are `const`, as a call through a pointer
is.

1. Reads on the calling thread, with [read](read.md); over a class with `async_read` alone, or a wrapper of the
   library over one, through one managed block of up to 1 MB for the whole call, filled by `async_read_full` a part
   at a time ([io::read_full](../read_full.md#how-it-works)).
2. The same for a task, with [async_read](read.md), or the class's own `async_read_full`: the task gives its worker
   back while it waits, and holds a copy of this value, so the stream lives while it runs.

## Parameters

| Parameter | Description |
|---|---|
| `buffer` | the bytes to fill, all of them: (1) the caller's memory, any contiguous bytes (an array on the stack, a `vector<byte>`, a `std::vector`, a slice), nothing of it kept once the call returns; (2) a slice, which the task holds, and its owner with it, until it ends |

## Return value

`buffer.size()`; 0 when the stream ends before the first byte, or when `buffer` is empty. Or the error:
`errc::unexpected_eof` (`is_eof()`) when the stream ends part way, with its `count()`; the error of a read, as the
stream gave it.

## Complexity

Linear in `buffer.size()`; the number of reads is the stream's, and over a class with `async_read` alone one task a
megabyte.

## Exceptions

- (1–2) `std::logic_error` when the reader is empty (default-constructed); (2) throws it at the call, before a task
  is made.
- (1) What the stream's `read` throws; over a class with `async_read` alone, what its task throws, rethrown by the wait.
- (2) What a read throws is the task's: its `co_await` rethrows it.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::reader packet = io::buffer("GIF89a, then a short rest");
    vector<byte> magic(6);
    packet.read_full(magic);
    println("{}", string(magic));

    vector<byte> block(100);
    auto rest = packet.async_read_full(block).wait();
    println("{}: {} bytes", rest.error().message(), rest.error().count());
    println("{}", packet.read_full(block).value());  // nothing left: the end
}
```

Output:

```text
GIF89a
read: unexpected end of stream: 19 bytes
0
```

## See also

- [io::read_full](../read_full.md): the same over any reader
- [read_all](read_all.md): everything to the end of the stream
- [sgcl::io::reader](README.md)
