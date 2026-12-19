[sgcl](../../README.md) › [net](../README.md) › [dtls](README.md)

# sgcl::net::dtls::client, async_client

```cpp
expected<connection, io::error> client(const udp::socket& s, const tls::config& c,         // (1)
                                       const options& o = {});
async::task<expected<connection, io::error>> async_client(udp::socket s, tls::config c,    // (2)
                                                          options o = {});
```

The client's handshake over a connected UDP socket of the program's ([udp::connect](../udp/connect.md)): a port it
chose, a socket it set options on. From then on the socket is the association's: its datagrams are read by the
association, and closing the [connection](connection/README.md) closes it. There is no address to take a name from,
so `c.server_name` names the server, or `c.insecure_skip_verify` takes any. The handshake is
[connect](connect.md)'s, with its costs.

1. Waits on the calling thread.
2. The same for a task.

## Parameters

| Parameter | Description |
|---|---|
| `s` | a UDP socket connected to the server |
| `c` | the name, the versions, the roots, the client certificate, ALPN, the session cache, DANE ([tls::config](../tls/config.md)) |
| `o` | the MTU, the retransmission's wait, the handshake's time, SRTP ([options](options.md)) |

## Return value

The [connection](connection/README.md), or the [io::error](../../io/error/README.md): `EINVAL` of a config the
handshake cannot start with (no `server_name` and no `insecure_skip_verify` among them), `ETIMEDOUT` when the
handshake did not end in `o.handshake_timeout`, the socket's error, or the alert or the certificate failure of the
category `"tls"`. The socket is closed when the call fails.

## Complexity

[connect](connect.md)'s.

## Exceptions

- (1–2) `std::logic_error` when `s` is empty (default-constructed), before the configuration's checks; (2) throws it
  at the call, before a task is made.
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

    net::udp::socket u = net::udp::connect(l.local_endpoint().to_string()).value();
    net::tls::config cfg;
    cfg.roots = crypto::x509::certificate_pool::from_pem(
        io::read_text("tests/net/tls_testdata/ca.pem"));
    println("{}", net::dtls::client(u, cfg).error().message());  // no name to check

    u = net::udp::connect(l.local_endpoint().to_string()).value();
    cfg.server_name = "localhost";
    net::dtls::connection c = net::dtls::client(u, cfg).value();
    println("{}", c.local_endpoint() == u.local_endpoint());
    if (auto done = c.close(); !done) println("{}", done.error().message());
    if (auto done = l.close(); !done) println("{}", done.error().message());
}
```

Output:

```text
tls a config without a server name to verify: Invalid argument
true
```

## See also

- [connect, async_connect](connect.md): over a socket of its own
- [udp::connect](../udp/connect.md): the socket
- [sgcl::net::dtls](README.md)
