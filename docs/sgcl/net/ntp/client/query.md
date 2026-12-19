[sgcl](../../../README.md) › [net](../../README.md) › [ntp](../README.md) › [client](README.md)

# sgcl::net::ntp::client::query, async_query

```cpp
expected<response, io::error> query() const;                                // (1)
async::task<expected<response, io::error>> async_query() const noexcept;    // (2)
```

One query of the client's server: without NTS the free [query](../query.md)'s; with NTS a cookie taken and the
query authenticated, a key exchange first when none is held ([client](README.md#how-it-works)).

1. Waits on the calling thread.
2. The same for a task.

## Parameters

None.

## Return value

The [response](../response.md), `authenticated` with NTS, or the [io::error](../../../io/error/README.md): those of
the free [query](../query.md); with NTS `errc::nts_key_exchange` (the server's Error or Warning record, its code in
the path; a malformed answer; no AEAD or protocol in common; no cookie; ALPN `ntske/1` not agreed; a retry before its
interval), `errc::nts_refused` when the server answers NAK again after a new key exchange, and the TLS error of a key
exchange that did not authenticate the server.

## Complexity

A round trip; with no cookie held, a key exchange before it.

## Exceptions

- (1) `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.
- (2) None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/crypto.h>
#include <sgcl/io.h>
#include <sgcl/net/ntp.h>
#include <sgcl/net/tls.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::ntp::server srv;
    srv.nts_tls.identities = {
        net::tls::identity(io::read_text("tests/net/tls_testdata/ecdsa.pem"),
                           crypto::read_secret("tests/net/tls_testdata/ecdsa.key"))};
    net::udp::socket u = net::udp::bind("127.0.0.1:0");
    srv.nts_server = "127.0.0.1";  // where the key exchange sends its clients
    srv.nts_port = u.local_endpoint().port();
    net::listener ke = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(u));
    auto exchanging = async::spawn(srv.async_serve_key_exchange(ke));

    net::tls::config cfg;
    cfg.roots = crypto::x509::certificate_pool::from_pem(
        io::read_text("tests/net/tls_testdata/ca.pem"));
    cfg.server_name = "localhost";
    net::ntp::client clock(ke.local_endpoint().to_string(), {.nts = true, .tls = cfg});
    auto r = clock.query();
    bool close_enough = r->offset.milliseconds() > -1000 && r->offset.milliseconds() < 1000;
    println("{} {}", r->authenticated, close_enough);

    cfg.roots = nullopt;  // the system's roots do not know the test CA
    net::ntp::client doubtful(ke.local_endpoint().to_string(), {.nts = true, .tls = cfg});
    println("{}", doubtful.query().error().code().message());
    srv.close();
    serving.wait();
    exchanging.wait();
}
```

Output:

```text
true true
tls: certificate signed by unknown authority
```

## See also

- [query, async_query](../query.md): one query without a client
- [client](README.md)
