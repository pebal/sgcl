[sgcl](../../README.md) › [net](../README.md) › [dtls](README.md)

# sgcl::net::dtls::connect, async_connect

```cpp
expected<connection, io::error> connect(const string& address, const tls::config& c = {},         // (1)
                                        const options& o = {});
async::task<expected<connection, io::error>> async_connect(string address, tls::config c = {},    // (2)
                                                           options o = {}) noexcept;
```

The client's side: a UDP socket of its own connected to `address` ([udp::connect](../udp/connect.md): the name
looked up, a port the system picks), then the handshake, DTLS 1.3 offered and DTLS 1.2 beside it as `c`'s versions
say. The server's chain is verified as [tls::connect](../tls/connect.md) verifies it, for the host of `address`
unless `c.server_name` names another; a TLSA record of `c.dane` must match it.

1. Waits on the calling thread.
2. The same for a task.

## How it works

The client sends its ClientHello, fragmented to `o.mtu` (the hybrid X25519MLKEM768 share left out when the MTU is
under 2000 bytes, unless it is the only group, since its 1216 bytes would cut the hello into two records), answers
the server's cookie (a HelloVerifyRequest in 1.2, a HelloRetryRequest in 1.3) with a second hello, and goes on as
TLS does. A flight not answered is sent again after `o.retransmit` (1 s by default), the wait doubling to 60 s, ten
times at most; the whole handshake ends at `o.handshake_timeout`. Two tasks of the association start here, one
reading the socket and one running the engine; after the handshake each received record costs one allocation, the
message kept for [receive](connection/receive.md). ECH is not offered over DTLS. With a `c.session_cache` a session
the same server gave is offered again, under the name `"dtls " + server name`, apart from TLS's.

## Parameters

| Parameter | Description |
|---|---|
| `address` | `"host:port"`: the server; its host is the name checked |
| `c` | the versions, the roots, the client certificate, ALPN, the session cache, DANE ([tls::config](../tls/config.md)) |
| `o` | the MTU, the retransmission's wait, the handshake's time, SRTP ([options](options.md)) |

## Return value

The [connection](connection/README.md), or the [io::error](../../io/error/README.md): the lookup's or the socket's,
`EINVAL` of a config the handshake cannot start with (as [tls::config](../tls/config.md) says, and one with an
`ech_config_list`), `ETIMEDOUT` when the handshake did not end in `o.handshake_timeout`, or the alert or the
certificate failure of the category `"tls"` ([tls](../tls/README.md#the-rules)).

## Complexity

One round trip more than TLS's handshake (the cookie), the flights sent again on loss.

## Exceptions

- (1) `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.
- (2) None.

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
    auto c = co_await l.async_accept();
    vector<byte> room(2048);
    auto n = co_await c->async_receive(room);
    co_await c->async_send(room.as_slice(0, *n));
}

int main() {
    net::tls::config server_cfg;
    server_cfg.identities = {
        net::tls::identity(io::read_text("tests/net/tls_testdata/ecdsa.pem"),
                           crypto::read_secret("tests/net/tls_testdata/ecdsa.key"))};
    net::dtls::listener l = net::dtls::listen("127.0.0.1:0", server_cfg).value();
    auto serving = async::spawn(echo(l));

    net::tls::config cfg;
    cfg.roots = crypto::x509::certificate_pool::from_pem(
        io::read_text("tests/net/tls_testdata/ca.pem"));
    cfg.server_name = "localhost";  // the test certificate's name
    string address = l.local_endpoint().to_string();
    net::dtls::connection c = net::dtls::connect(address, cfg).value();
    println("{}", c.state().version == net::tls::version::tls13);
    c.send(string("ping").as_span());
    vector<byte> room(2048);
    size_t n = c.receive(room).value();
    println("{}", string(room.as_slice(0, n)));

    cfg.roots = nullopt;  // the system's roots: the test CA is not among them
    auto refused = net::dtls::connect(address, cfg);
    println("{}", refused.error().code().message());
    serving.wait();
    if (auto done = c.close(); !done) println("{}", done.error().message());
    if (auto done = l.close(); !done) println("{}", done.error().message());
}
```

Output:

```text
true
ping
tls: certificate signed by unknown authority
```

## See also

- [client, async_client](client.md): over a socket of the program's
- [listen, async_listen](listen.md): the other side
- [tls::connect](../tls/connect.md): the same over a stream
- [sgcl::net::dtls](README.md)
