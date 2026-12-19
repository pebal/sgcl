[sgcl](../../../README.md) › [net](../../README.md) › [dtls](../README.md) › [connection](README.md)

# sgcl::net::dtls::connection::state

```cpp
tls::state state() const;
```

What the handshake settled, as [tls::state_of](../../tls/state_of.md) gives it for TLS: `version` (`tls12` for DTLS
1.2, `tls13` for DTLS 1.3), the cipher suite, the group, the server name, the ALPN protocol, the peer's chain,
whether the session was resumed, and on a client the TLSA record DANE matched ([tls::state](../../tls/state.md)).

## Parameters

None.

## Return value

The [tls::state](../../tls/state.md), a copy.

## Complexity

Linear in the size of the peer's chain.

## Exceptions

`std::logic_error` when the handle is empty (default-constructed).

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
    server_cfg.alpn = {"coap"};
    net::dtls::listener l = net::dtls::listen("127.0.0.1:0", server_cfg).value();
    async::go(echo(l));

    net::tls::config cfg;
    cfg.roots = crypto::x509::certificate_pool::from_pem(
        io::read_text("tests/net/tls_testdata/ca.pem"));
    cfg.server_name = "localhost";
    cfg.alpn = {"coap"};
    cfg.max_version = net::tls::version::tls12;  // DTLS 1.2
    net::dtls::connection c = net::dtls::connect(l.local_endpoint().to_string(), cfg).value();
    net::tls::state s = c.state();
    println("{} {} {}", s.version == net::tls::version::tls12, s.alpn, s.peer_certificates.size());
    if (auto done = c.close(); !done) println("{}", done.error().message());
    if (auto done = l.close(); !done) println("{}", done.error().message());
}
```

Output:

```text
true coap 1
```

## See also

- [tls::state](../../tls/state.md)
- [connection](README.md)
