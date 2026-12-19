[sgcl](../../../README.md) › [net](../../README.md) › [ntp](../README.md) › [server](README.md)

# sgcl::net::ntp::server::key_exchanges

```cpp
uint64_t key_exchanges() const noexcept;
```

The NTS key exchanges completed so far, by every [serve_key_exchange](serve_key_exchange.md) of the server and its
copies: those that gave a client keys and cookies. An exchange counts once the write of its answer has returned, so
a client may hold its keys and cookies before the count shows it: the example reads the count after the serves end.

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
    println("{}", srv.key_exchanges());
    net::ntp::client clock(ke.local_endpoint().to_string(), {.nts = true, .tls = cfg});
    clock.query();
    srv.close();
    serving.wait();
    exchanging.wait();
    println("{}", srv.key_exchanges());
}
```

Output:

```text
0
1
```

## See also

- [answered](answered.md)
- [server](README.md)
