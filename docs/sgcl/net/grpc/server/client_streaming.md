[sgcl](../../../README.md) › [net](../../README.md) › [grpc](../README.md) › [server](README.md)

# sgcl::net::grpc::server::client_streaming

```cpp
template<class Req, class Resp, class F>
void client_streaming(const string& method, F f) const;
```

Serves a method whose client streams: each call's requests decoded as they come into the channel given to
`f(context, async::channel<Req> in)`, which the call closes at the client's end; `f` reads them and returns a task of
`expected<Resp, error>`, the one response or the status. A request that does not decode ends the call `internal`,
`in` closed. A handler that closes `in` itself has the rest of the requests dropped, and so does one that returns
before the client's end: its return ends the call, the response or the status goes out, and the request's side is
ended by the server (the [server](README.md)'s rules say how), so a client that keeps its side open still sees it at
once.

## Parameters

| Parameter | Description |
|---|---|
| `method` | the method's path |
| `f` | the handler: `(context, async::channel<Req>)` |

## Return value

None.

## Complexity

Constant.

## Exceptions

- `invalid_argument` for a path that does not begin with `/`.

## Example

```cpp
#include <sgcl/async.h>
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

async::task<expected<number, net::grpc::error>> largest(net::grpc::context,
                                                        async::channel<number> in) {
    number top;
    while (auto n = co_await in.receive()) {
        top.value = std::max(top.value, n->value);
    }
    co_return top;
}

int main() {
    net::grpc::server srv;
    srv.client_streaming<number, number>("/demo.Math/Max", largest);
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    net::grpc::channel ch("http://" + l.local_endpoint().to_string());
    auto call = ch.client_stream<number, number>("/demo.Math/Max");
    for (int64_t v : {4, 17, 9}) {
        call.requests().send(number{v}).wait();
    }
    println("{}", call.response()->value);
    srv.close();
}
```

Output:

```text
17
```

## See also

- [channel::client_stream](../channel/client_stream.md)
- [sgcl::net::grpc::server](README.md)
