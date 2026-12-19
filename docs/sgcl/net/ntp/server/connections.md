[sgcl](../../../README.md) › [net](../../README.md) › [ntp](../README.md) › [server](README.md)

# sgcl::net::ntp::server::connections

```cpp
size_t connections() const noexcept;
```

The NTS key exchanges in progress now, by every [serve_key_exchange](serve_key_exchange.md) of the server and its
copies: the connections accepted whose session has not ended, which `max_connections` bounds and, per address,
`max_connections_per_address`. A connection those refused, closed at its accept, is not counted.

## Parameters

None.

## Return value

The count.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/crypto.h>
#include <sgcl/io.h>
#include <sgcl/net/ntp.h>
#include <sgcl/net/tls.h>
#include <sgcl/net.h>

using namespace sgcl;
using namespace std::chrono_literals;

int main() {
    net::ntp::server srv;
    srv.nts_tls.identities = {
        net::tls::identity(io::read_text("tests/net/tls_testdata/ecdsa.pem"),
                           crypto::read_secret("tests/net/tls_testdata/ecdsa.key"))};
    net::listener ke = net::tcp::listen("127.0.0.1:0");
    auto exchanging = async::spawn(srv.async_serve_key_exchange(ke));

    net::tls::config cfg;
    cfg.roots = crypto::x509::certificate_pool::from_pem(
        io::read_text("tests/net/tls_testdata/ca.pem"));
    cfg.server_name = "localhost";
    cfg.alpn = {"ntske/1"};
    println("{}", srv.connections());
    // a client that completes its handshake and sends no request: a session in progress
    net::connection silent = net::tls::connect(ke.local_endpoint().to_string(), cfg);
    while (srv.connections() == 0) {
        async::sleep(1ms).wait();
    }
    println("{}", srv.connections());
    if (auto done = silent.close(); !done) println("{}", done.error().message());
    while (srv.connections() != 0) {
        async::sleep(1ms).wait();
    }
    println("{}", srv.connections());
    srv.close();
    exchanging.wait();
}
```

Output:

```text
0
1
0
```

## See also

- [key_exchanges](key_exchanges.md)
- [server](README.md)
