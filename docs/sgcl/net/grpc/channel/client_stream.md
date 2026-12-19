[sgcl](../../../README.md) › [net](../../README.md) › [grpc](../README.md) › [channel](README.md)

# sgcl::net::grpc::channel::client_stream

```cpp
template<class Req, class Resp>
client_call<Req, Resp> client_stream(const string& method, const call_options& o = {}) const;
```

Starts a call whose client streams: the program sends its requests on the call's
[requests](../client_call/requests.md) channel, closes it, and takes the one response with
[response](../client_call/response.md). The requests go as HTTP/2's flow control lets them, while the server reads.

It never waits. Over gRPC-Web, which has no client streaming, the call ends at once `unimplemented`.

## Parameters

| Parameter | Description |
|---|---|
| `method` | the method's path |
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

struct number {
    int64_t value = 0;

    void describe(field_list& f) {
        f.add("value", value).number(1);
    }
};

async::task<expected<number, net::grpc::error>> add_up(net::grpc::context,
                                                       async::channel<number> in) {
    number total;
    while (auto n = co_await in.receive()) {
        total.value += n->value;
    }
    co_return total;
}

int main() {
    net::grpc::server srv;
    srv.client_streaming<number, number>("/demo.Math/Sum", add_up);
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    net::grpc::channel ch("http://" + l.local_endpoint().to_string());
    auto call = ch.client_stream<number, number>("/demo.Math/Sum");
    for (int i : range(1, 101)) {
        call.requests().send(number{i}).wait();
    }
    println("{}", call.response()->value);
    srv.close();
}
```

Output:

```text
5050
```

## See also

- [client_call::response](../client_call/response.md)
- [server::client_streaming](../server/client_streaming.md)
- [sgcl::net::grpc::channel](README.md)
