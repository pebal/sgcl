[sgcl](../../../README.md) › [net](../../README.md) › [acme](../README.md) › [manager](README.md)

# sgcl::net::acme::manager::tls_config

```cpp
tls::config tls_config() const;
```

A server's [TLS config](../../tls/config.md) of the manager's certificates: its `identity_for` gives each hello the
identity of its name ([certificate](certificate.md)), and to the CA's hello of tls-alpn-01 (`acme-tls/1` alone) the
challenge's certificate; its `alpn` is `h2`, `http/1.1` and `acme-tls/1`, so that tls-alpn-01 is validated on the
server's own port (an HTTP server completes the list as it does, [server::serve_tls](../../http/server/serve_tls.md)).
Its `identity_for_timeout` is 3 × the number of `options::challenges` × the `poll_timeout` of `options::client` (at
least 3 ×, a wildcard's dns-01 when the list is empty), so that the first handshake for a name waits for the name's
orders: an order waits three times, each within `poll_timeout` (the authorization valid, the order ready, the order
valid after its finalize), and a name takes one order a challenge type. With the default two types and `poll_timeout`
of 3 minutes, 6 ×: 18 minutes; a manager of one type, 3 ×. What is not counted: the requests between the waits (a program that
wants them bounded sets the client's HTTP timeout), the pause the CA's `Retry-After` asks for after the finalize, and,
for dns-01, the program's publisher. A handshake past the bound fails with `ETIMEDOUT` while the order goes on, and
the next handshake for the name joins the order or is served from memory; until the order ends, the handshake's
place in its listener's `max_handshakes` and in its address's share stays taken. The config's `handshake_timeout`, 10
seconds by default, counts the client's bytes and the handshake's own work, not the wait for the order. The rest is
the defaults of a config, for the program to change in the copy it gets.

## Parameters

None.

## Return value

The config.

## Complexity

Constant.

## Exceptions

None but running out of memory.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/acme.h>

using namespace sgcl;

int main() {
    net::acme::test_server ca({.skip_validation = true});
    net::acme::manager certificates({"example.com"},
                                    {.directory_url = ca.directory_url(), .accept_terms = true});
    net::listener incoming = net::tls::listen("127.0.0.1:0", certificates.tls_config());
    auto accepting = async::spawn([](net::listener l) -> async::task<> {
        auto c = co_await l.async_accept();
        co_await c->async_write("hello\n");
        if (auto done = co_await c->async_close(); !done) println("{}", done.error().message());
    }(incoming));

    net::tls::config cfg;
    cfg.server_name = "example.com";
    cfg.roots = ca.roots();   // the test CA's
    auto c = net::tls::connect("127.0.0.1:" + to_string(incoming.local_endpoint().port()), cfg);
    auto served = net::tls::state_of(*c)->peer_certificates[0];
    println("{} {}", **c->read_line(), served.dns_names()[0]);
    accepting.wait();
    if (auto done = incoming.close(); !done) println("{}", done.error().message());
    certificates.close();
}
```

Output:

```text
hello example.com
```

## See also

- [tls::config](../../tls/config.md): `identity_for`
- [http::serve_tls](../../http/serve_tls.md)
- [sgcl::net::acme::manager](README.md)
