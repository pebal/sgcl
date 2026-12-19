[sgcl](../../README.md) › [net](../README.md) › [dns](../dns/README.md) › [name_server](README.md)

# sgcl::net::dns::name_server::serve_https, async_serve_https

```cpp
expected<void, io::error> serve_https(const string& address, const net::tls::config& c) const;         // (1)
async::task<expected<void, io::error>> async_serve_https(const string& address,                        // (2)
                                                         const net::tls::config& c) const noexcept;
```

Serves DNS over HTTPS (RFC 8484) on the address (`":443"`) at `/dns-query`, through an
[http::server](../http/server/README.md) of its own: HTTP/2 and HTTP/1.1 by ALPN, the [doh](doh.md) handler's requests.
That server takes the name server's `max_connections` and `max_connections_per_address`: one serve_https holds at most
`max_connections` connections at once (zero: no limit) and one peer address at most its share of them, counted for this serve apart from
the TCP and TLS connections of [serve](serve.md) and [serve_tls](serve_tls.md) and of every other serve_https; a
connection past either is closed at once, nothing read. [close](close.md) and [shutdown](shutdown.md) close that HTTP
server with the rest while the serve runs; the server lets go of it when the serve ends, so that serves one after
another keep nothing of the ones that ended. A serve_https after a close or a shutdown ends at once with
`net::errc::server_closed`, as every serve does. The fields are read at the call, as [serve](serve.md) reads them: one
that does not read is the serve's error before anything listens, no socket opened and nothing kept.

1. Waits on the calling thread, as [task::wait](../../async/task/wait.md) is for a thread.
2. The same for a task.

## Parameters

| Parameter | Description |
|---|---|
| `address` | where to listen |
| `c` | the TLS config |

## Return value

The error of a field that does not read, [serve](serve.md)'s same error and text (`EINVAL` for an empty
[tsig_key](../dns-tsig_key/README.md) in `update_keys` or `transfer_keys`, `net::errc::invalid_address` for a name that
does not read); else the HTTP server's: `net::errc::server_closed` after a close or a shutdown, and at once for a serve
that starts after them.

## Complexity

Each request linear in its answer.

## Exceptions

- (1) `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.
- (2) None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/crypto.h>
#include <sgcl/io.h>
#include <sgcl/net/dns_server.h>
#include <sgcl/net/http.h>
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
    async::go(ns.async_serve_https(":8443", tls));
    println("serving DNS over HTTPS at https://localhost:8443/dns-query");
    ns.close();
}
```

Output:

```text
serving DNS over HTTPS at https://localhost:8443/dns-query
```

## See also

- [doh](doh.md): the handler for a server of the program's
- [serve_tls](serve_tls.md)
- [sgcl::net::dns::name_server](README.md)
