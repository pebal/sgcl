[sgcl](../../../README.md) › [net](../../README.md) › [grpc](../README.md) › [context](README.md)

# sgcl::net::grpc::context::metadata

```cpp
grpc::metadata metadata() const;
```

Returns the [metadata](../metadata/README.md) of the call's request: the fields of its head the program's, the
protocol's own left out (`grpc-timeout`, `content-type`, `te`, the codings). An authentication check reads its token
here, in `authorization`, which a client sends by its channel's
[credentials](../channel-options.md) ([use](../server/use.md) shows one).

## Parameters

None.

## Return value

The metadata, a copy.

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
        return hello{ctx.metadata().get("client-version").value_or("unknown")};
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    net::grpc::channel ch("http://" + l.local_endpoint().to_string());
    net::grpc::call_options o;
    o.metadata.add("client-version", "2.1");
    println("{}", ch.call<hello, hello>("/demo.Greeter/Hello", {"Ann"}, o)->name);
    srv.close();
}
```

Output:

```text
2.1
```

## See also

- [call_options](../call_options.md): the client's side
- [sgcl::net::grpc::context](README.md)
