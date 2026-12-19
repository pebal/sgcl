[sgcl](../../README.md) › [io](../README.md) › [stream](README.md)

# sgcl::io::stream::read_full, async_read_full

```cpp
expected<size_t, error> read_full(span<byte> buffer) const;                               // (1)
async::task<expected<size_t, error>> async_read_full(const slice<byte>& buffer) const;    // (2)
```

Fills the whole of `buffer` from the stream, reading as many times as it takes: [io::read_full](../read_full.md)
over the reader half, the class's own `read_full` and `async_read_full` where it declares them itself. The stream
ending before the first byte is the end of the stream, 0; ending part way is `errc::unexpected_eof`, the bytes read
until then at the front of `buffer` and their number the error's [count](../error/count.md).

1. Reads on the calling thread; over a class with `async_read` alone, through one managed block of up to 1 MB for
   the whole call, filled by `async_read_full` a part at a time ([io::read_full](../read_full.md#how-it-works)).
2. The same for a task, which gives its worker back while it waits.

## Parameters

| Parameter | Description |
|---|---|
| `buffer` | the bytes to fill, all of them: (1) the caller's memory, any contiguous bytes (an array on the stack, a `vector<byte>`, a `std::vector`, a slice), nothing of it kept once the call returns; (2) a slice, which the task holds, and its owner with it, until it ends |

## Return value

`buffer.size()`; 0 when the stream ends before the first byte, or when `buffer` is empty. Or the error:
`errc::unexpected_eof` (`is_eof()`) when the stream ends part way, with its `count()`; the error of a read, as the
class gave it.

## Complexity

Linear in `buffer.size()`; the number of reads is the class's, and over a class with `async_read` alone one task a
megabyte.

## Exceptions

- (1–2) `std::logic_error` when the value is empty (default-constructed); (2) throws it at the call, before a task is
  made.
- (1) What the class's `read` throws; over a class with `async_read` alone, what its task throws, rethrown by the wait.
- (2) What a read throws is the task's: its `co_await` rethrows it.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

// A file opened to read and write: a stream both ways, with a position
constexpr io::open_flags rw = io::open_flags::read | io::open_flags::write |
                              io::open_flags::create | io::open_flags::truncate;

int main() {
    io::file f = io::open("records.bin", rw).value();
    f.write("ab12cd");
    f.rewind();
    io::stream s = f;
    vector<byte> record(4);
    println("{} {}", *s.read_full(record), string(record));
    auto cut = s.async_read_full(record).wait();
    println("{}: {} bytes", cut.error().message(), cut.error().count());
    println("{}", *s.read_full(record));
    if (auto done = s.close(); !done) println("{}", done.error().message());
}
```

Output:

```text
4 ab12
read: unexpected end of stream: 2 bytes
0
```

## See also

- [io::read_full](../read_full.md): the same over any reader
- [read_all](read_all.md): everything to the end of the stream
- [sgcl::io::stream](README.md)
