[sgcl](../../../README.md) › [net](../../README.md) › [dtls](../README.md) › [connection](README.md)

# sgcl::net::dtls::connection::send, async_send

```cpp
expected<size_t, io::error> send(span<const byte> message) const;                               // (1)
async::task<expected<size_t, io::error>> async_send(const slice<const byte>& message) const;    // (2)
```

Sends `message` as one record in one datagram, sealed under the current keys. Nothing comes back for it: whether the
peer got it is the application's question, as over UDP. During a KeyUpdate data goes on under the old keys until
the update is acknowledged.

1. On the calling thread; `message` is any contiguous memory, read where it lies.
2. The same for a task, which holds `message`, a slice that keeps its owner, until it ends.

## How it works

The message is sealed under the association's lock into the datagram, which is then written to the socket: one
datagram, one system call, the datagram's bytes wiped after it; the send waits for nothing from the peer. The write
deadline ([set_write_deadline](set_write_deadline.md)) is read once, when the send starts: one that has passed fails
the send before anything is sealed, so no record number is spent on it; otherwise, while the socket has no room, the
wait ends at the deadline, the datagram perhaps still leaving after. Without a deadline this costs a send one atomic
load; with one, a reading of the clock and the race of the write against a timer.

## Parameters

| Parameter | Description |
|---|---|
| `message` | at most [max_message_size](max_message_size.md) bytes; may be empty |

## Return value

`message.size()`, or the [io::error](../../../io/error/README.md): `EMSGSIZE` for a message longer than
[max_message_size](max_message_size.md) (nothing sent), `ETIMEDOUT` past the [write deadline](set_write_deadline.md)
(`is_timeout()`), `io::errc::closed` after [close](close.md), the failure that ended the association.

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
    println("{}", c.send(string("hello").as_span()).value());
    vector<byte> big(c.max_message_size() + 1);
    println("{}", c.send(big).error().code() == std::errc::message_size);
    if (auto done = c.close(); !done) println("{}", done.error().message());
    if (auto done = l.close(); !done) println("{}", done.error().message());
}
```

Output:

```text
5
true
```

## See also

- [receive, async_receive](receive.md): the other way
- [max_message_size](max_message_size.md): the limit
- [set_write_deadline](set_write_deadline.md): the deadline
- [connection](README.md)
