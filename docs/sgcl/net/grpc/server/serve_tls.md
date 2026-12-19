[sgcl](../../../README.md) › [net](../../README.md) › [grpc](../README.md) › [server](README.md)

# sgcl::net::grpc::server::serve_tls, async_serve_tls

```cpp
expected<void, io::error> serve_tls(const string& address, const net::tls::config& c) const;         // (1), from net::mixin::server
async::task<expected<void, io::error>> async_serve_tls(const string& address,                        // (2)
                                                       const net::tls::config& c) const noexcept;
```

Serves calls over TLS on the address with the config, HTTP/2 by ALPN `h2` (and HTTP/1.1 for gRPC-Web), until
[shutdown](shutdown.md) or [close](close.md): [serve](serve.md) over a TLS listener, its ALPN completed with `h2` and
`http/1.1`. A channel reaches it at `https://`.

1. Blocks the calling thread (main's).
2. The same as a task.

(1) comes from [net::mixin::server](../../mixin/server/serve_tls.md), the form for a thread: (2) waited for.

## Parameters

| Parameter | Description |
|---|---|
| `address` | where to listen |
| `c` | the TLS config: the server's identities |

## Return value

`net::errc::server_closed` after shutdown or close; or the error of the listen.

## Complexity

Linear in the calls served.

## Exceptions

None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <sgcl/net/grpc.h>
#include <sgcl/net/tls.h>
#include <sgcl/net.h>

using namespace sgcl;
using namespace std::chrono_literals;

struct hello {
    string name;

    void describe(field_list& f) {
        f.add("name", name).number(1);
    }
};

int main() {
    net::tls::config tls;
    tls.identities = {
        net::tls::identity(io::read_text("tests/net/tls_testdata/ecdsa.pem"),
                           crypto::read_secret("tests/net/tls_testdata/ecdsa.key"))};
    net::grpc::server srv;
    srv.unary<hello, hello>("/demo.Greeter/Hello", [](net::grpc::context, hello h) {
        return hello{"hello, " + h.name};
    });
    auto serving = async::spawn(srv.async_serve_tls("127.0.0.1:50443", tls));
    async::sleep(100ms).wait();  // the listener up

    net::grpc::channel::options o;
    o.tls.roots = crypto::x509::certificate_pool::from_pem(
        io::read_text("tests/net/tls_testdata/ca.pem"));
    net::grpc::channel ch("https://127.0.0.1:50443", o);
    println("{}", ch.call<hello, hello>("/demo.Greeter/Hello", {"Ann"})->name);
    srv.close();
}
```

Output:

```text
hello, Ann
```

## See also

- [serve](serve.md)
- [tls::config](../../tls/config.md)
- [sgcl::net::grpc::server](README.md)
