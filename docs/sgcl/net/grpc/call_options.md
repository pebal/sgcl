[sgcl](../../README.md) › [net](../README.md) › [grpc](README.md)

# sgcl::net::grpc::call_options

```cpp
#include <sgcl/net/grpc/channel.h>   // or <sgcl/net/grpc.h>

namespace sgcl::net::grpc {
    struct call_options {
        duration timeout = duration::zero();
        async::stop_token stop;
        grpc::metadata metadata;
        bool compress = false;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::grpc::call_options` is how one call goes: its timeout, its stop, its metadata and whether its requests
are compressed. A plain struct, its fields set by name, `{.timeout = 2s}`; the forms of a call without it take its
defaults. Go puts the first two in a `context.Context` and the rest in `grpc.CallOption`s.

## Member objects

| Member | Description |
|---|---|
| `timeout` | the call's deadline from its start: sent as `grpc-timeout` (the server's [context](context/README.md) stops at it) and kept on this side, where the call ends `deadline_exceeded` when it passes whatever the server does; zero, the default, takes the channel's ([channel::options](channel-options.md)), `duration::max()` none |
| `stop` | a stop cancels the call: its HTTP/2 stream reset, its status `cancelled`; none by default |
| `metadata` | sent with the request's head, after the channel's |
| `compress` | the requests gzip'd (`grpc-encoding: gzip`); the responses are taken in gzip whatever this says; false by default |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <sgcl/net/grpc.h>
#include <sgcl/net.h>

using namespace sgcl;
using namespace std::chrono_literals;

struct hello {
    string name;

    void describe(field_list& f) {
        f.add("name", name).number(1);
    }
};

async::task<expected<hello, net::grpc::error>> slow_hello(net::grpc::context ctx, hello h) {
    co_await async::sleep(1s);  // slower than the client waits
    co_return hello{"hello, " + h.name};
}

int main() {
    net::grpc::server srv;
    srv.unary<hello, hello>("/demo.Greeter/Hello", slow_hello);
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    net::grpc::channel ch("http://" + l.local_endpoint().to_string());
    auto r = ch.call<hello, hello>("/demo.Greeter/Hello", {"Ann"}, {.timeout = 50ms});
    println("{}", net::grpc::to_string(r.error().code()));
    srv.close();
}
```

Output:

```text
DEADLINE_EXCEEDED
```

## See also

- [channel::options](channel-options.md): the channel's defaults
- [channel::call](channel/call.md): a call that takes them
- [sgcl::net::grpc](README.md)
