[sgcl](../../README.md) › [net](../README.md) › [grpc](README.md) › [server](server/README.md) › options

# sgcl::net::grpc::server::options

```cpp
#include <sgcl/net/grpc/server.h>   // or <sgcl/net/grpc.h>

namespace sgcl::net::grpc {
    class server {
    public:
        struct options {
            size_t max_receive = 4 * 1024 * 1024;
            size_t max_send = 0;
            duration message_idle_timeout = std::chrono::seconds(60);
            bool health = false;
            bool reflection = false;
            bool web = true;
            uint32_t max_concurrent_streams = 0;
            function<void(const string&)> on_error;
        };
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::grpc::server::options` is what a [server](server/README.md) is made with: the limits of its messages and
of the wait inside one, the services the library serves for it, gRPC-Web, the calls of one connection at once, where
its handlers' exceptions are told. A
plain struct, its fields set by name, `net::grpc::server srv({.health = true});`; the
[constructor](server/server.md) without it takes its defaults. No field decides who is served: a server serves every
client's call of a method it has, the health and reflection services' among them when these fields turn them on,
until a check of [use](server/use.md) refuses it.

## Member objects

| Member | Description |
|---|---|
| `max_receive` | a request's message larger ends its call `resource_exhausted`, checked on its length before its bytes; 4 MB by default, gRPC's |
| `max_send` | a response's message larger ends its call `resource_exhausted`; 0, the default, no limit of its own: a message of 4 GiB or more, which a frame's 4-byte length cannot carry, is refused the same way whatever the setting |
| `message_idle_timeout` | a request's message begun (its prefix read) whose next bytes do not come within it while a read waits for them: its HTTP/2 stream is reset and the call cancelled (`cancelled`); between messages nothing is timed, a bidi stream may be quiet, and a handler slow to take the messages is no stall; HTTP/1.1's bodies have the [http::server](../http/server/README.md)'s `body_idle_timeout`; 60 s by default; zero: none |
| `health` | the health service (`grpc.health.v1.Health`, Check and Watch) served, the server as a whole (`""`) serving; the status of a service set by [set_serving_status](server/set_serving_status.md); false by default |
| `reflection` | server reflection (`grpc.reflection.v1` and `v1alpha`) served: the services, and the descriptors [add_descriptor](server/add_descriptor.md) gave, for grpcurl and Postman; false by default |
| `web` | gRPC-Web (`application/grpc-web`, `+proto`, `-text`) taken on the same paths; true by default |
| `max_concurrent_streams` | the calls one connection may have at once (HTTP/2's `SETTINGS_MAX_CONCURRENT_STREAMS`) under [serve](server/serve.md); 0, the default, the HTTP server's 250 |
| `on_error` | a `function<void(const string&)>`: a handler's or a check's exception, told with the method and the exception's `what()` (a constant text for an exception that is no `std::exception`); its call ends `internal` with the text "internal error", nothing of the exception sent; empty by default: a line on stderr |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/grpc.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::grpc::server with({.health = true});
    net::grpc::server without;
    net::listener a = net::tcp::listen("127.0.0.1:0");
    net::listener b = net::tcp::listen("127.0.0.1:0");
    auto serving_a = async::spawn(with.async_serve(a));
    auto serving_b = async::spawn(without.async_serve(b));
    net::grpc::channel to_a("http://" + a.local_endpoint().to_string());
    net::grpc::channel to_b("http://" + b.local_endpoint().to_string());
    println("{}", net::grpc::check_health(to_a).has_value());
    println("{}", net::grpc::to_string(net::grpc::check_health(to_b).error().code()));
    with.close();
    without.close();
}
```

Output:

```text
true
UNIMPLEMENTED
```

## See also

- [server](server/README.md): the server made with them
- [sgcl::net::grpc](README.md)
