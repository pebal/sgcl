[sgcl](../../../README.md) › [net](../../README.md) › [ntp](../README.md) › [client](README.md)

# sgcl::net::ntp::client::cookies

```cpp
size_t cookies() const noexcept;
```

The NTS cookies the client holds now: 0 before the first key exchange, eight after it, and again eight after each
authenticated answer, which brings a new cookie for the one it used. Without NTS always 0.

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
    println("{}", clock.cookies());
    clock.query();
    println("{}", clock.cookies());
    srv.close();
    serving.wait();
    exchanging.wait();
}
```

Output:

```text
0
8
```

## See also

- [query, async_query](query.md)
- [client](README.md)
