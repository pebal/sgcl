[sgcl](../../../README.md) › [net](../../README.md) › [grpc](../README.md) › [context](README.md)

# sgcl::net::grpc::context::operator bool

```cpp
explicit operator bool() const noexcept;
```

Checks whether the handle holds a call: `false` for one made by the default constructor.

## Parameters

None.

## Return value

`true` when it holds one.

## Complexity

Constant.

## Exceptions

None.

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
        return hello{static_cast<bool>(ctx) ? "a call" : "none"};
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
a call
```

## See also

- [(constructor)](context.md)
- [sgcl::net::grpc::context](README.md)
