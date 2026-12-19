[sgcl](../../../README.md) › [net](../../README.md) › [grpc](../README.md) › [client_call](README.md)

# sgcl::net::grpc::client_call\<Req, Resp\>::trailer

```cpp
grpc::metadata trailer() const;
```

Returns the [metadata](../metadata/README.md) of the response's trailer, once the call has ended (after
[finish](finish.md)): what the handler set with [context::set_trailer](../context/set_trailer.md), the status's own
fields left out. Before the end, and for a call that ended on this side, empty.

## Parameters

None.

## Return value

The metadata.

## Complexity

Linear in the fields.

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

async::task<expected<void, net::grpc::error>> timed(net::grpc::context ctx, hello h,
                                                    async::channel<hello> out) {
    co_await out.send(hello{"hello, " + h.name});
    net::grpc::metadata m;
    m.add("items", "1");
    ctx.set_trailer(m);
    co_return expected<void, net::grpc::error>();
}

int main() {
    net::grpc::server srv;
    srv.server_streaming<hello, hello>("/demo.Greeter/Hello", timed);
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    net::grpc::channel ch("http://" + l.local_endpoint().to_string());
    auto call = ch.server_stream<hello, hello>("/demo.Greeter/Hello", {"Ann"});
    call.finish();
    println("{}", *call.trailer().get("items"));
    srv.close();
}
```

Output:

```text
1
```

## See also

- [header](header.md): the metadata of the head
- [sgcl::net::grpc::client_call](README.md)
