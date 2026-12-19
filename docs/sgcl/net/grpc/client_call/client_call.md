[sgcl](../../../README.md) › [net](../../README.md) › [grpc](../README.md) › [client_call](README.md)

# sgcl::net::grpc::client_call\<Req, Resp\>::client_call

```cpp
client_call() noexcept;                            // (1)
client_call(const client_call& other) noexcept;    // (2), implicitly declared
```

1. A handle that holds no call: [operator bool](operator_bool.md) says `false`; every other operation throws
   `std::logic_error`, an async form at the call, before its task is made. A call is made by a [channel](../channel/README.md)'s
   [server_stream](../channel/server_stream.md), [client_stream](../channel/client_stream.md) or
   [bidi_stream](../channel/bidi_stream.md).
2. A handle of the same call as `other`: the same channels, the same end.

## Parameters

| Parameter | Description |
|---|---|
| `other` | the handle copied |

## Complexity

Constant.

## Exceptions

None.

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

async::task<expected<void, net::grpc::error>> echo_each(net::grpc::context,
                                                        async::channel<hello> in,
                                                        async::channel<hello> out) {
    while (auto m = co_await in.receive()) {
        co_await out.send(hello{"echo " + m->name});
    }
    co_return expected<void, net::grpc::error>();
}

int main() {
    net::grpc::client_call<hello, hello> none;
    println("{}", static_cast<bool>(none));
    net::grpc::server srv;
    srv.bidi_streaming<hello, hello>("/demo.Echo/Chat", echo_each);
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    net::grpc::channel ch("http://" + l.local_endpoint().to_string());
    auto call = ch.bidi_stream<hello, hello>("/demo.Echo/Chat");
    auto same = call;
    same.requests().close();
    println("{}", call.finish().has_value());
    srv.close();
}
```

Output:

```text
false
true
```

## See also

- [channel::bidi_stream](../channel/bidi_stream.md)
- [sgcl::net::grpc::client_call](README.md)
