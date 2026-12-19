[sgcl](../../../README.md) › [net](../../README.md) › [mixin](../README.md) › [server](README.md)

# sgcl::net::mixin::server\<D\>::serve_tls

```cpp
expected<void, io::error> serve_tls(const string& address, const net::tls::config& c) const;
```

Listens over TLS on `address` with the config `c`, the handshake first on every connection, and serves on the
calling thread until the server is shut down or closed: `D`'s `async_serve_tls` waited for. It is Go's
`ListenAndServeTLS`. For a thread of the program's, never a worker. Takes part where `D` has
`async_serve_tls`: every server of streams but `socks5::server` and `ssh::server`.

What the server adds to the config (an ALPN list completed, as [http::server::serve_tls](../../http/server/serve_tls.md)
does) is the member's own.

## Parameters

| Parameter | Description |
|---|---|
| `address` | the address to listen on, `"host:port"`; no host is every address, port 0 a free one |
| `c` | the server's TLS: its identities, groups, cipher suites, ALPN, handshake timeout ([tls::config](../../tls/config.md)) |

## Return value

Never a value: [errc](../../errc.md)`::server_closed` once the server was shut down or closed, or the error of the
listen, as the member's `async_serve_tls` gives it.

## Complexity

A task for each connection, for as long as it lives.

## Exceptions

- `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.
- What `D`'s `async_serve_tls` throws at the call: `std::invalid_argument` of an [imap::server](../../imap/server/README.md)
  or a [pop3::server](../../pop3/server/README.md) whose `backend` is empty.

## Example

The test certificate of the tree (run from its root):

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net/tls.h>

using namespace sgcl;

int main() {
    net::tls::config tls;
    tls.identities = {
        net::tls::identity(io::read_text("tests/net/tls_testdata/ecdsa.pem"),
                           crypto::read_secret("tests/net/tls_testdata/ecdsa.key"))};
    net::http::server srv;
    srv.route("GET /hello", [](net::http::request req, net::http::response_writer w) {
        w.write("hello over " + req.proto() + "\n");
    });
    auto served = srv.serve_tls(":8443", tls);
    println("{}", served.error().message());
}
```

A request to it:

```text
$ curl -s --http1.1 --cacert tests/net/tls_testdata/ca.pem https://localhost:8443/hello
hello over HTTP/1.1
```

## See also

- [serve](serve.md): without TLS, or a TLS listener of the program's
- [shutdown](shutdown.md): what ends it gracefully
- [sgcl::net::mixin::server](README.md)
