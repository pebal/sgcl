[sgcl](../../README.md) › [net](../README.md) › [connection](README.md)

# sgcl::net::connection::close_write, async_close_write

```cpp
expected<void, io::error> close_write() const;                       // (1)
async::task<expected<void, io::error>> async_close_write() const;    // (2)
```

Ends the writing half of the connection, `shutdown(SHUT_WR)`: the peer reads the end of the stream, a read of 0,
and this side can still read what the peer sends. Go's `CloseWrite` of a `*net.TCPConn`. A pair in memory does the
same: the other end reads the end, a write of this end fails, and the timer of a write deadline
([set_write_deadline](set_write_deadline.md)) is cancelled, as [close](close.md) cancels both directions'. The
connection itself stays open until [close](close.md).

1. On the calling thread. A socket's half, a pair in memory's, a simulated network's and an SSH channel's (its EOF)
   end at once. Over [TLS](../tls/README.md) the closing record (`close_notify`) is written first, after the write
   in progress, and the thread waits while the socket has no room for it, as a write waits. Not for a task on a
   worker, which awaits (2): there a build with assertions says so where the `close_notify` waits for the socket
   ([The rules of net](../README.md#the-rules), 2); a call that finds room waits for nothing and is not asserted.
2. The same for a task, which holds no worker while it waits; a socket, a pair in memory, a simulated network and
   an SSH channel answer in place.

## How it works

Over TLS, (2) awaits the record's lock (another task's write in progress ends first), then writes `close_notify`,
with the tail of a record before it, by awaited writes: the task's frame waits for room in the socket, not a worker.
Then it awaits the transport's half, so TLS over TLS waits in the task as well. A peer that reads nothing holds it
no longer than the write deadline in effect: the program's when one is set, left as it was; else one of 5 s from
the call, put back to none afterwards. 5 s covers the peer's next acknowledgement, which frees the room for a few
dozen bytes, and two losses of the segment, resent after 1 s and then 2 s (RFC 6298, the retransmission timeout
doubled per loss). A wait that ends so is a failed write: the writes after it fail too, and the transport's half
stays open, as after a failed (1). (2) allocates its task's frames (the connection's and the transport's; over
TLS one more per write of the record), nothing else; over a socket it makes the one system call of (1).

## Parameters

None.

## Return value

Nothing; or the [io::error](../../io/error/README.md), its operation `close_write`: `io::errc::closed` on a connection
already closed, the `errno` of `shutdown` otherwise. Over TLS, the error of the write of `close_notify`: `ETIMEDOUT`
(`is_timeout()`) when the write deadline, or (2)'s 5 s, passed.

## Complexity

Constant: one system call on a socket; over TLS, the writes of one record.

## Exceptions

- (1–2) `std::logic_error` when the handle is empty (default-constructed); (2) throws it at the call, before a task
  is made.
- (1) Over [TLS](../tls/README.md), which writes its closing record (`close_notify`) first and waits for the socket to
  take it, `std::system_error` when the thread of the reactor, or of the timers, which its first use starts, cannot
  be made; none for a socket and a pair in memory.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;

// Reads the whole request, to its end, then answers
async::task<> count(net::listener l) {
    net::connection c = co_await l.async_accept();
    string request = (co_await c.async_read_all_text()).value();
    co_await c.async_write(to_string(request.size()) + " bytes received");
    if (auto done = co_await c.async_close(); !done) println("{}", done.error().message());
}

int main() {
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto server = async::spawn(count(l));
    net::connection c = net::tcp::connect(l.local_endpoint());
    c.write("the whole request");
    c.close_write();  // the server's read_all ends here
    println("{}", c.read_all_text().value());
    server.wait();
    if (auto done = c.close(); !done) println("{}", done.error().message());
}
```

Output:

```text
17 bytes received
```

## See also

- [close, async_close](close.md): both ways
- [read_all](read_all.md): what reads to the end the peer marks
- [sgcl::net::connection](README.md)
