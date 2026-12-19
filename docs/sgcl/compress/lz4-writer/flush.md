[sgcl](../../README.md) › [compress](../README.md) › [lz4](../lz4/README.md) › [writer](README.md)

# sgcl::compress::lz4::writer::flush, async_flush

```cpp
expected<void, io::error> flush() const;                       // (1)
async::task<expected<void, io::error>> async_flush() const;    // (2)
```

Compresses the block gathered so far and writes it to `out`, so that the other side can decode everything written:
a stream of messages, a response sent in parts. Each flush ends a block early, which costs its header (four bytes,
eight with block checksums) and what a longer block would have found; with linked blocks the next block still
refers to the data before the flush. A flush with nothing gathered writes nothing.

1. Blocks the calling thread for the work and the write of `out`.
2. Returns a task that does the same and gives the worker back while `out` writes.

## Parameters

None.

## Return value

Nothing, or the writer's error: a failure of `out` (kept as the first error), a flush after the close
(`io::errc::closed`), or the first error the writer gave before.

## Complexity

Linear in what the writer holds.

## Exceptions

- (1–2) `std::logic_error` when the writer is an empty handle (default-constructed), at the call: (2) before its task
  is made.
- (1) What the `write` of `out` throws; the errors of the stream and of the format are returned.
- (2) Nothing else: the task carries what it throws.

## Example

```cpp
#include <sgcl/compress.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::buffer sink;
    compress::lz4::writer w(sink);
    w.write("first message");
    println("before the flush: {} bytes", sink.size());
    w.flush();
    println("after it: {} bytes", sink.size());

    compress::lz4::reader r(sink);  // the stream is not closed: read what is there
    byte message[13];
    r.read_full(message);
    println("{}", string(span<const byte>(message)));
}
```

Output:

```text
before the flush: 7 bytes
after it: 24 bytes
first message
```

## See also

- [close](close.md): the end of the stream
- [sgcl::compress::lz4::writer](README.md)
