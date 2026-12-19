[sgcl](../../README.md) › [net](../README.md) › [connection](README.md)

# sgcl::net::connection::read_full, async_read_full

```cpp
expected<size_t, io::error> read_full(span<byte> buffer) const;                               // (1)
async::task<expected<size_t, io::error>> async_read_full(const slice<byte>& buffer) const;    // (2)
```

Fills the whole of `buffer` from the connection, reading as many times as it takes: Go's `io.ReadFull(c, b)`. The
stream ending before the first byte is the end of the stream, a result of 0 (Go's `io.EOF`); ending part way is
`io::errc::unexpected_eof`, which carries the number of bytes read. It is [io::read_full](../../io/read_full.md) over
the connection, its form for a task the connection's own, which a [reader](../../io/reader/README.md) made of the
connection calls too.

1. On the calling thread, into the caller's memory, of which nothing is kept once it returns: a [read](read.md) a
   piece. Not for a task on a worker, which awaits (2): where the call waits for the socket, a build with assertions
   says so ([The rules of net](../README.md#the-rules), 2); a call that finds the socket ready waits for nothing and
   is not asserted.
2. The same for a task, which holds no worker while it waits, and holds `buffer` until it ends: one loop that holds
   the connection's read lock from the first piece to the last.

## How it works

(2) is one task, whose frame reads every piece. It takes the read lock once, before the first piece, and lets go of
it after the last, so a read of another task or thread on the same connection waits for the whole call and is given
what comes after it, never bytes from its middle. Two readers of one connection are outside io's rule of one reader
at a time ([The rules of io](../../io/README.md#the-rules), 5): the connection keeps their reads apart, but which of
them reads first is the scheduler's choice. Over a pair [in_memory](in_memory.md), the wait for the writer's bytes is
made in that frame too, so the call costs one task frame however many pieces it takes, and a wait allocates nothing;
over a [simulated_network](../simulated_network/README.md), bytes that are there are taken in it, and a piece that has
to wait costs the transport's wait besides; over a socket, TLS and the other protocols' connections, each piece is the
transport's read for a task, as a task's [read](read.md) makes it. After [read_line](read_line.md), the pieces come
through its buffer, as a read's do.

(1) makes no task: it reads by [read](read.md), which takes the read lock for each piece, so a read of another thread
may take bytes between two of them.

## Parameters

| Parameter | Description |
|---|---|
| `buffer` | the bytes to fill, all of them: (1) the caller's memory, any contiguous bytes (an array on the stack, a `vector<byte>`, a `std::vector`, a slice); (2) a slice, which the task holds, and its owner with it, until it ends — a `vector<byte>` converts to it |

## Return value

`buffer.size()`; 0 when the stream ends before the first byte, and at once, with nothing read, for an empty
`buffer`; or the [io::error](../../io/error/README.md):
`io::errc::unexpected_eof` (`is_eof()`), its operation `read`, when the stream ends part way, the bytes read until
then at the front of `buffer` and their number in the error's [count](../../io/error/count.md); the error of a
[read](read.md) otherwise, as the read gave it.

## Complexity

Linear in `buffer.size()`; the number of reads is the network's.

## Exceptions

- (1–2) `std::logic_error` when the handle is empty (default-constructed); (2) throws it at the call, before a task
  is made.
- (1) `std::system_error` when a read has to wait and the thread of the reactor, or of the timers, which its first
  use starts, cannot be made.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    auto [a, b] = net::connection::in_memory();
    auto writing = async::spawn([a]() -> async::task<> {
        co_await a.async_write("head");
        co_await a.async_write("er and body");
        if (auto done = a.close(); !done) println("{}", done.error().message());
    });
    vector<byte> header(6);
    println("{}", b.read_full(header).value());
    println("{}", string(header));

    vector<byte> rest(100);
    auto r = b.read_full(rest);
    println("{} {} {}", r.error().message(), r.error().is_eof(), r.error().count());
    writing.wait();
}
```

Output:

```text
6
header
read: unexpected end of stream true 9
```

## See also

- [read, async_read](read.md): what has come, at least one byte
- [read_all](read_all.md): everything to the end
- [sgcl::net::connection](README.md)
