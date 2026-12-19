[sgcl](../../../README.md) › [net](../../README.md) › [grpc](../README.md) › [client_call](README.md)

# sgcl::net::grpc::client_call\<Req, Resp\>::cancel

```cpp
void cancel() const;
```

Cancels the call: its HTTP/2 stream reset (the server's [context](../context/README.md) stops), its channels
closed, its status `cancelled`. A call that has ended keeps its status. The same as the stop of its
[call_options](../call_options.md).

## Parameters

None.

## Return value

None.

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
    call.requests().send(hello{"a"}).wait();
    println("{}", call.responses().receive().wait()->name);
    call.cancel();
    println("{}", net::grpc::to_string(call.finish().error().code()));
    srv.close();
}
```

Output:

```text
echo a
CANCELLED
```

## See also

- [finish](finish.md)
- [call_options](../call_options.md): a stop of the call's
- [sgcl::net::grpc::client_call](README.md)
