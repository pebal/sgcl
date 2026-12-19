[sgcl](../../../README.md) › [net](../../README.md) › [grpc](../README.md) › [channel](README.md)

# sgcl::net::grpc::channel::server_stream

```cpp
template<class Req, class Resp>
client_call<Req, Resp> server_stream(const string& method, const Req& request,
                                     const call_options& o = {}) const;
```

Starts a call whose server streams: the request sent, the responses received on the call's
[responses](../client_call/responses.md) channel as they come, its end given by [finish](../client_call/finish.md).
Its [requests](../client_call/requests.md) channel is closed already: the one request is its side.

It never waits: the call runs on the scheduler. One that cannot start (the channel closed) has ended already, its
status the error.

## Parameters

| Parameter | Description |
|---|---|
| `method` | the method's path |
| `request` | the request |
| `o` | the call's options |

## Return value

The call.

## Complexity

Constant to start; the call is linear in its messages.

## Exceptions

`std::logic_error` when the handle is empty (default-constructed).

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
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

async::task<expected<void, net::grpc::error>> count_to_three(net::grpc::context, hello h,
                                                             async::channel<hello> out) {
    for (int i : range(3)) {
        co_await out.send(hello{h.name + " " + to_string(i + 1)});
    }
    co_return expected<void, net::grpc::error>();
}

int main() {
    net::grpc::server srv;
    srv.server_streaming<hello, hello>("/demo.Counter/Count", count_to_three);
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    net::grpc::channel ch("http://" + l.local_endpoint().to_string());
    auto call = ch.server_stream<hello, hello>("/demo.Counter/Count", {"tick"});
    auto in = call.responses();
    while (auto m = in.receive().wait()) {
        println("{}", m->name);
    }
    println("{}", call.finish().has_value());
    srv.close();
}
```

Output:

```text
tick 1
tick 2
tick 3
true
```

## See also

- [client_call](../client_call/README.md)
- [server::server_streaming](../server/server_streaming.md): the server's side
- [sgcl::net::grpc::channel](README.md)
