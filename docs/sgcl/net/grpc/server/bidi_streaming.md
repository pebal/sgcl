[sgcl](../../../README.md) › [net](../../README.md) › [grpc](../README.md) › [server](README.md)

# sgcl::net::grpc::server::bidi_streaming

```cpp
template<class Req, class Resp, class F>
void bidi_streaming(const string& method, F f) const;
```

Serves a method where both sides stream: `f(context, async::channel<Req> in, async::channel<Resp> out)` reads the
requests as they come and sends its responses as it likes, both at once, and returns a task of `expected<void, error>`,
the status. `in` is closed at the client's end, `out` by the call when the handler returns, after the responses it
sent. The handler's return ends the call: the status goes out after those responses whether or not the client has
ended its requests, the requests not read are dropped and the request's side is ended by the server (the
[server](README.md)'s rules say how), so a client that keeps its side open still sees the status at once.

## Parameters

| Parameter | Description |
|---|---|
| `method` | the method's path |
| `f` | the handler: `(context, async::channel<Req>, async::channel<Resp>)` |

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

async::task<expected<void, net::grpc::error>> running_total(net::grpc::context,
                                                            async::channel<number> in,
                                                            async::channel<number> out) {
    number total;
    while (auto n = co_await in.receive()) {
        total.value += n->value;
        co_await out.send(total);
    }
    co_return expected<void, net::grpc::error>();
}

int main() {
    net::grpc::server srv;
    srv.bidi_streaming<number, number>("/demo.Math/Total", running_total);
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    net::grpc::channel ch("http://" + l.local_endpoint().to_string());
    auto call = ch.bidi_stream<number, number>("/demo.Math/Total");
    for (int64_t v : {5, 10, 20}) {
        call.requests().send(number{v}).wait();
        print("{} ", call.responses().receive().wait()->value);
    }
    call.requests().close();
    println("{}", call.finish().has_value());
    srv.close();
}
```

Output:

```text
5 15 35 true
```

## See also

- [channel::bidi_stream](../channel/bidi_stream.md)
- [sgcl::net::grpc::server](README.md)
