[sgcl](../../README.md) › [net](../README.md) › [dns](../dns/README.md) › [name_server](README.md)

# sgcl::net::dns::name_server::serve_tls, async_serve_tls

```cpp
expected<void, io::error> serve_tls(const string& address, const net::tls::config& c) const;         // (1), from net::mixin::server
async::task<expected<void, io::error>> async_serve_tls(const string& address,                        // (2)
                                                       const net::tls::config& c) const noexcept;
```

Serves DNS over TLS (RFC 7858) on the address (`":853"`) until [shutdown](shutdown.md) or [close](close.md): each
connection's TLS handshake by the config (its identities, tickets and resumption, as any [tls::listen](../tls/listen.md)),
`"dot"` added to its ALPN list (RFC 9103 asks it for zone transfers; a client that offers none is served too), then
TCP's framing and pipelining. A query padded (RFC 8467) gets its response padded to a block of 468 bytes; the
client's SNI is the hooks' `server_name`. Zone transfers over it (XoT) need the ALPN `dot`.

1. Waits on the calling thread, as [task::wait](../../async/task/wait.md) is for a thread.
2. The same for a task.

(1) comes from [net::mixin::server](../mixin/server/serve_tls.md), the form for a thread: (2) waited for.

## Parameters

| Parameter | Description |
|---|---|
| `address` | where to listen |
| `c` | the TLS config: the server's identities |

## Return value

As [serve](serve.md)'s.

## Complexity

Each query linear in its answer.

## Exceptions

- (1) `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.
- (2) None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/crypto.h>
#include <sgcl/io.h>
#include <sgcl/net/dns_server.h>
#include <sgcl/net.h>
#include <sgcl/net/tls.h>

using namespace sgcl;

int main() {
    net::dns::name_server ns;
    ns.put_zone(net::dns::zone("example.test.", {
        {.name = "www", .type = net::dns::type::a, .ttl = 300, .data = "192.0.2.10"},
    }));
    net::tls::config tls;
    tls.identities = {net::tls::identity(io::read_text("tests/net/tls_testdata/ecdsa.pem"),
                                         crypto::read_secret("tests/net/tls_testdata/ecdsa.key"))};
    net::listener l = net::tls::listen("127.0.0.1:0", tls);  // a TLS listener of the program's: DoT too
    async::go(ns.async_serve(l));

    net::dns::server dot = "tls://127.0.0.1:" + to_string(l.local_endpoint().port());
    dot.name = "localhost";  // the name in the test certificate
    net::dns::options o = {.servers = {dot}, .roots_pem = io::read_text("tests/net/tls_testdata/ca.pem")};
    println("{}", net::dns::lookup("www.example.test.", o).value()[0]);
    ns.close();
}
```

Output:

```text
192.0.2.10
```

## See also

- [serve_https](serve_https.md)
- [serve](serve.md)
- [sgcl::net::dns::name_server](README.md)
