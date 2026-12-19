[sgcl](../../../README.md) › [net](../../README.md) › [grpc](../README.md) › [client_call](README.md)

# sgcl::net::grpc::client_call\<Req, Resp\>::responses

```cpp
async::channel<Resp> responses() const;
```

Returns the channel the server's messages come on, decoded, in their order; the call closes it at its end, after
the last one, whatever the end (the status OK or an error: [finish](finish.md) tells). A message waits in it until
the program receives it, and the call's reading waits while it is full: HTTP/2's flow control then holds the
server. Once [finish](finish.md) has been asked, what nobody receives is dropped.

## Parameters

None.

## Return value

The channel, the call's own.

## Complexity

Constant.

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

async::task<expected<void, net::grpc::error>> squares(net::grpc::context, number n,
                                                      async::channel<number> out) {
    for (int64_t i : range(int64_t(1), n.value + 1)) {
        co_await out.send(number{i * i});
    }
    co_return expected<void, net::grpc::error>();
}

int main() {
    net::grpc::server srv;
    srv.server_streaming<number, number>("/demo.Math/Squares", squares);
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    net::grpc::channel ch("http://" + l.local_endpoint().to_string());
    auto call = ch.server_stream<number, number>("/demo.Math/Squares", {4});
    string line;
    for (auto m : call.responses()) {
        line = line + (line.empty() ? "" : " ") + to_string(m.value);
    }
    println("{}", line);
    srv.close();
}
```

Output:

```text
1 4 9 16
```

## See also

- [requests](requests.md)
- [finish](finish.md)
- [sgcl::net::grpc::client_call](README.md)
