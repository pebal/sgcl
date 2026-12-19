[sgcl](../../../README.md) › [net](../../README.md) › [grpc](../README.md) › [client_call](README.md)

# sgcl::net::grpc::client_call\<Req, Resp\>::requests

```cpp
async::channel<Req> requests() const;
```

Returns the channel the program sends its requests on: each one sent goes out framed as HTTP/2's flow control lets
it, and [close](../../../async/channel/close.md) ends the client's side (the stream's END_STREAM). The channel holds a
few messages: a send waits while the server does not read. The call closes it when it ends first (its error, its
cancel, the server's status), and a send then fails. For a call whose server alone streams the channel is closed
from the start: its one request was given to [server_stream](../channel/server_stream.md).

## Parameters

None.

## Return value

The channel, the call's own (a copy of its handle).

## Complexity

Constant.

## Exceptions

`std::logic_error` when the handle is empty (default-constructed).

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
    net::grpc::server srv;
    srv.bidi_streaming<hello, hello>("/demo.Echo/Chat", echo_each);
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    net::grpc::channel ch("http://" + l.local_endpoint().to_string());
    auto call = ch.bidi_stream<hello, hello>("/demo.Echo/Chat");
    auto out = call.requests();
    out.send(hello{"a"}).wait();
    out.send(hello{"b"}).wait();
    out.close();
    auto in = call.responses();
    while (auto m = in.receive().wait()) {
        println("{}", m->name);
    }
    srv.close();
}
```

Output:

```text
echo a
echo b
```

## See also

- [responses](responses.md)
- [async::channel](../../../async/channel/README.md)
- [sgcl::net::grpc::client_call](README.md)
