[sgcl](../../README.md) › [net](../README.md) › [connection](README.md)

# sgcl::net::connection::copy_to, async_copy_to

```cpp
expected<size_t, io::error> copy_to(const io::writer& w) const;                           // (1)
expected<size_t, io::error> copy_to(const connection& other) const;                       // (2)
async::task<expected<size_t, io::error>> async_copy_to(io::writer w) const;               // (3)
async::task<expected<size_t, io::error>> async_copy_to(const connection& other) const;    // (4)
```

Reads this connection to the end of its stream and writes everything to `w`: Go's `io.Copy(w, c)`. `w` is any
writer of io as a value ([io::writer](../../io/writer/README.md)): a [file](../../io/file/README.md), a
[buffer](../../io/buffer/README.md), a [response_writer](../http/response_writer/README.md), a callable that takes
the bytes, `io::stdout`, each converted at the call; another connection takes the overload of its own — an echo is
`c.copy_to(c)`, a proxy two of them, one each way. It is the form [io::mixin::reader](../../io/mixin/reader/copy_to.md)
gives every reader, the connection's own.

1. On the calling thread, into any writer.
2. On the calling thread, into another connection, by the library's own loop between two connections.
3. The same as (1) for a task, which holds no worker while it waits. The task holds a copy of this handle and the
   value of `w`, whose owner keeps the writer.
4. The same as (2) for a task; the task holds copies of both handles.

## How it works

A connection given as `other` is copied to by the library's own loop between two connections, as before; any other
writer by [io::copy](../../io/copy.md) (`io::async_copy` for (3)), as that page says: a block of 32 KB on the stack
of the call, or a managed one in the task's frame, read into and written out until the end of the stream, with no
allocation per block, or one call where the writer has a way of its own.

## Parameters

| Parameter | Description |
|---|---|
| `w` | the writer to write to, as a value |
| `other` | the connection to write to; this connection itself for an echo |

## Return value

The number of bytes copied; or the [io::error](../../io/error/README.md) of the [read](read.md) or the write that
failed, the bytes copied before it lost.

## Complexity

Linear in the bytes copied.

## Exceptions

- (1–4) `std::logic_error` when the handle is empty (default-constructed), this connection checked first; (2), (4)
  the same when `other` is empty; (1), (3) the `std::logic_error` of an empty `w` (default-constructed, or made of
  an empty stream or a null pointer). (3–4) throw them at the call, before a task is made.
- (1–2) `std::system_error` when a read or a write has to wait and the thread of the reactor, or of the timers,
  which its first use starts, cannot be made; (1) what the class behind `w` throws.
- (3–4) What a write throws is the task's: its `co_await` rethrows it.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;

async::task<> echo(net::listener l) {
    net::connection c = co_await l.async_accept();
    size_t n = (co_await c.async_copy_to(c)).value();  // reads to the end and writes it back
    println("echoed {}", n);
    if (auto done = co_await c.async_close(); !done) println("{}", done.error().message());
}

int main() {
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto server = async::spawn(echo(l));
    net::connection c = net::tcp::connect(l.local_endpoint());
    c.write("echo me");
    c.close_write();
    println("{}", c.read_all_text().value());
    server.wait();
    if (auto done = c.close(); !done) println("{}", done.error().message());
}
```

Output:

```text
echoed 7
echo me
```

Into any writer of io, a buffer and a lambda:

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::listener l = net::tcp::listen("127.0.0.1:0");
    net::connection out = net::tcp::connect(l.local_endpoint());
    net::connection in = l.accept().value();
    out.write("first stream");
    out.close_write();
    io::buffer kept;
    println("{} {}", in.copy_to(kept).value(), kept.text());

    net::connection out2 = net::tcp::connect(l.local_endpoint());
    net::connection in2 = l.accept().value();
    out2.write("second");
    out2.close_write();
    size_t seen = 0;
    println("{} {}", in2.copy_to([&](span<const byte> b) { seen += b.size(); }).value(), seen);
    if (auto done = in.close(); !done) println("{}", done.error().message());
    if (auto done = in2.close(); !done) println("{}", done.error().message());
    if (auto done = out.close(); !done) println("{}", done.error().message());
    if (auto done = out2.close(); !done) println("{}", done.error().message());
}
```

Output:

```text
12 first stream
6 6
```

## See also

- [read_from](read_from.md): a file into the connection
- [copy_from](../../io/mixin/writer/copy_from.md): the other way, any reader into the connection
- [read_all](read_all.md): to the end, into memory
- [sgcl::net::connection](README.md)
