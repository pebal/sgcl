[sgcl](../../../README.md) › [net](../../README.md) › [dtls](../README.md) › [connection](README.md)

# sgcl::net::dtls::connection::receive, async_receive

```cpp
expected<size_t, io::error> receive(span<byte> buffer) const;                               // (1)
async::task<expected<size_t, io::error>> async_receive(const slice<byte>& buffer) const;    // (2)
```

The next message the peer sent, copied into `buffer`: its size, or `buffer`'s when it is longer (the rest of it is
lost, as a UDP datagram's is). A buffer of 16384 bytes takes any message. Messages come in the order their records
came, which may not be the order they were sent; a lost one never comes.

1. Waits on the calling thread; `buffer` is any contiguous memory, written in place.
2. The same for a task, which holds `buffer`, a slice that keeps its owner, until it ends.

## How it works

The message was opened and queued by the association's task when its record came; a receive takes it from the
queue, copies it out and wipes the queue's copy: a copy, no allocation, no system call. A
[read deadline](set_read_deadline.md) is read when the receive starts.

## Parameters

| Parameter | Description |
|---|---|
| `buffer` | where the message is copied |

## Return value

The message's size, 0 for an empty message, or the [io::error](../../../io/error/README.md): `io::errc::closed` after
the peer's `close_notify` (the messages before it received first) and after [close](close.md); `ETIMEDOUT`
(`is_timeout()`) past the read deadline; the alert or the failure that ended the association (category `"tls"`).

## Complexity

Linear in the message's size.

## Exceptions

- (1–2) `std::logic_error` when the handle is empty (default-constructed); (2) throws it at the call, before a task
  is made.
- (1) `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/crypto.h>
#include <sgcl/io.h>
#include <sgcl/net/dtls.h>
#include <sgcl/net/tls.h>
#include <sgcl/net.h>

using namespace sgcl;

async::task<> echo(net::dtls::listener l) {
    for (;;) {
        auto c = co_await l.async_accept();
        if (!c) {
            co_return;
        }
        vector<byte> room(2048);
        while (auto n = co_await c->async_receive(room)) {
            co_await c->async_send(room.as_slice(0, *n));
        }
    }
}

int main() {
    net::tls::config server_cfg;
    server_cfg.identities = {
        net::tls::identity(io::read_text("tests/net/tls_testdata/ecdsa.pem"),
                           crypto::read_secret("tests/net/tls_testdata/ecdsa.key"))};
    net::dtls::listener l = net::dtls::listen("127.0.0.1:0", server_cfg).value();
    async::go(echo(l));

    net::tls::config cfg;
    cfg.roots = crypto::x509::certificate_pool::from_pem(
        io::read_text("tests/net/tls_testdata/ca.pem"));
    cfg.server_name = "localhost";
    net::dtls::connection c = net::dtls::connect(l.local_endpoint().to_string(), cfg).value();
    c.send(string("a message longer than the buffer").as_span());
    vector<byte> room(9);
    size_t n = c.receive(room).value();
    println("{}", string(room.as_slice(0, n)));
    if (auto done = c.close(); !done) println("{}", done.error().message());
    if (auto done = l.close(); !done) println("{}", done.error().message());
}
```

Output:

```text
a message
```

## See also

- [send, async_send](send.md): the other way
- [set_read_deadline](set_read_deadline.md): a receive that gives up
- [connection](README.md)
