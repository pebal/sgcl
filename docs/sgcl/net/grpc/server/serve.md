[sgcl](../../../README.md) › [net](../../README.md) › [grpc](../README.md) › [server](README.md)

# sgcl::net::grpc::server::serve, async_serve

```cpp
expected<void, io::error> serve(const string& address) const;                                // (1), from net::mixin::server
async::task<expected<void, io::error>> async_serve(const string& address) const noexcept;    // (2)
expected<void, io::error> serve(const net::listener& l) const;                               // (3), from net::mixin::server
async::task<expected<void, io::error>> async_serve(const net::listener& l) const;            // (4)
```

Serves calls until [shutdown](shutdown.md) or [close](close.md), as an [http::server](../../http/server/README.md)
whose every request goes to the server: HTTP/2 by prior knowledge (h2c) and HTTP/1.1 (gRPC-Web) on a plain
connection, h2 by ALPN on a TLS one, no limit on a request's whole body (each message is bounded by `max_receive`),
no read or write timeout (a stream may last).

- (1–2) Listens on `address` as [tcp::listen](../../tcp/listen.md) does: `":50051"` every address of both families.
- (3–4) The connections of a listener the program made: one on port 0, or a [TLS](../../tls/listen.md) one, whose
  ALPN should name `h2`.

(1) and (3) block the calling thread (main's); (2) and (4) are their tasks. A server may be served more than once at a
time, on several addresses or listeners: each serve answers every call of the server.

(1) and (3) come from [net::mixin::server](../../mixin/server/serve.md), the forms for a thread: (2) and (4) waited
for.

## Parameters

| Parameter | Description |
|---|---|
| `address` | where to listen, `"host:port"` |
| `l` | the listener |

## Return value

`net::errc::server_closed` after shutdown or close; or the error of the listen.

## Complexity

Linear in the calls served.

## Exceptions

(3–4) `std::logic_error` when `l` is empty (default-constructed), at the call, before a task is made: the server
keeps nothing of it.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <sgcl/net/grpc.h>
#include <sgcl/net.h>

using namespace sgcl;

struct hello {
    string name;

    void describe(field_list& f) {
        f.add("name", name).number(1);
    }
};

int main() {
    net::grpc::server srv;
    srv.unary<hello, hello>("/demo.Greeter/Hello", [](net::grpc::context, hello h) {
        return hello{"hello, " + h.name};
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    net::grpc::channel ch("http://" + l.local_endpoint().to_string());
    println("{}", ch.call<hello, hello>("/demo.Greeter/Hello", {"Ann"})->name);
    srv.shutdown();
    println("{}", serving.wait().error().code() == net::errc::server_closed);
}
```

Output:

```text
hello, Ann
true
```

## See also

- [serve_tls](serve_tls.md): over TLS
- [handler](handler.md): mounted in a server of the program's
- [sgcl::net::grpc::server](README.md)
