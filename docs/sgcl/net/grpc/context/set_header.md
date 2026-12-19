[sgcl](../../../README.md) › [net](../../README.md) › [grpc](../README.md) › [context](README.md)

# sgcl::net::grpc::context::set_header

```cpp
void set_header(const grpc::metadata& m) const;
```

Sets the [metadata](../metadata/README.md) sent with the response's head: before the first message goes; later, the head has gone and it is dropped. A call that sends no message sends it with its status (Trailers-Only). The protocol's own keys are left out.

## Parameters

| Parameter | Description |
|---|---|
| `m` | the metadata |

## Return value

None.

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

async::task<expected<void, net::grpc::error>> greet(net::grpc::context ctx, hello h,
                                                    async::channel<hello> out) {
    net::grpc::metadata m;
    m.add("served-by", "node-3");
    ctx.set_header(m);
    co_await out.send(hello{"hello, " + h.name});
    co_return expected<void, net::grpc::error>();
}

int main() {
    net::grpc::server srv;
    srv.server_streaming<hello, hello>("/demo.Greeter/Hello", greet);
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    net::grpc::channel ch("http://" + l.local_endpoint().to_string());
    auto call = ch.server_stream<hello, hello>("/demo.Greeter/Hello", {"Ann"});
    println("{}", *call.header()->get("served-by"));
    call.finish();
    srv.close();
}
```

Output:

```text
node-3
```

## See also

- [set_trailer](set_trailer.md)
- [client_call::header](../client_call/header.md)
- [sgcl::net::grpc::context](README.md)
