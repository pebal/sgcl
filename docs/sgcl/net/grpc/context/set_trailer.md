[sgcl](../../../README.md) › [net](../../README.md) › [grpc](../README.md) › [context](README.md)

# sgcl::net::grpc::context::set_trailer

```cpp
void set_trailer(const grpc::metadata& m) const;
```

Sets the [metadata](../metadata/README.md) sent with the call's status, in the trailer: what is known only at the end (a count, a cost). The protocol's own keys are left out.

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

int main() {
    net::grpc::server srv;
    srv.unary<hello, hello>("/demo.Greeter/Hello", [](net::grpc::context ctx, hello h) {
        net::grpc::metadata m;
        m.add("cost-units", "3");
        ctx.set_trailer(m);
        return hello{"hello, " + h.name};
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    net::grpc::channel ch("http://" + l.local_endpoint().to_string());
    auto call = ch.server_stream<hello, hello>("/demo.Greeter/Hello", {"Ann"});
    call.finish();
    println("{}", *call.trailer().get("cost-units"));
    srv.close();
}
```

Output:

```text
3
```

## See also

- [set_header](set_header.md)
- [client_call::trailer](../client_call/trailer.md)
- [sgcl::net::grpc::context](README.md)
