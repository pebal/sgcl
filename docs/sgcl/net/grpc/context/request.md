[sgcl](../../../README.md) › [net](../../README.md) › [grpc](../README.md) › [context](README.md)

# sgcl::net::grpc::context::request

```cpp
http::request request() const;
```

Returns the HTTP request under the call: its TLS state ([tls](../../http/request/tls.md): the client's certificates), the user an HTTP middleware let in ([authenticated_user](../../http/request/authenticated_user.md)), its fields as they came. Its body is the call's: read through the call, never from here.

## Parameters

None.

## Return value

The request.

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

int main() {
    net::grpc::server srv;
    srv.unary<hello, hello>("/demo.Greeter/Hello", [](net::grpc::context ctx, hello h) {
        return hello{ctx.request().proto()};
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    net::grpc::channel ch("http://" + l.local_endpoint().to_string());
    println("{}", ch.call<hello, hello>("/demo.Greeter/Hello", {"Ann"})->name);
    srv.close();
}
```

Output:

```text
HTTP/2.0
```

## See also

- [peer](peer.md)
- [http::request](../../http/request/README.md)
- [sgcl::net::grpc::context](README.md)
