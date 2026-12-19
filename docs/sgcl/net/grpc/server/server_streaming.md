[sgcl](../../../README.md) › [net](../../README.md) › [grpc](../README.md) › [server](README.md)

# sgcl::net::grpc::server::server_streaming

```cpp
template<class Req, class Resp, class F>
void server_streaming(const string& method, F f) const;
```

Serves a method whose server streams: each call's request decoded and given to
`f(context, Req, async::channel<Resp> out)`, which sends its responses on `out` and returns a task of
`expected<void, error>`, the call's status. The responses go out as they are sent, those waiting together in one
flush. When the client goes, `out` is closed and a send on it fails: the handler ends its loop on that, or on its
context's [stop](../context/stop.md).

## Parameters

| Parameter | Description |
|---|---|
| `method` | the method's path |
| `f` | the handler: `(context, Req, async::channel<Resp>)` |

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

async::task<expected<void, net::grpc::error>> countdown(net::grpc::context, number from,
                                                        async::channel<number> out) {
    for (int64_t i = from.value; i > 0; --i) {
        if (!co_await out.send(number{i})) {
            break;
        }
    }
    co_return expected<void, net::grpc::error>();
}

int main() {
    net::grpc::server srv;
    srv.server_streaming<number, number>("/demo.Math/Countdown", countdown);
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    net::grpc::channel ch("http://" + l.local_endpoint().to_string());
    auto call = ch.server_stream<number, number>("/demo.Math/Countdown", {3});
    for (auto n : call.responses()) {
        print("{} ", n.value);
    }
    println("{}", call.finish().has_value());
    srv.close();
}
```

Output:

```text
3 2 1 true
```

## See also

- [channel::server_stream](../channel/server_stream.md)
- [sgcl::net::grpc::server](README.md)
