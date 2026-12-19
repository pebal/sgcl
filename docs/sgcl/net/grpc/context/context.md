[sgcl](../../../README.md) › [net](../../README.md) › [grpc](../README.md) › [context](README.md)

# sgcl::net::grpc::context::context

```cpp
context() noexcept;                        // (1)
context(const context& other) noexcept;    // (2), implicitly declared
```

1. A handle that holds no call: [operator bool](operator_bool.md) says `false`; every other operation throws
   `std::logic_error`. The server makes the context of each call and gives it to the
   call's handler.
2. A handle of the same call as `other`: a task the handler starts may take one.

## Parameters

| Parameter | Description |
|---|---|
| `other` | the handle copied |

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
        net::grpc::context copy = ctx;
        return hello{copy.method()};
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    net::grpc::channel ch("http://" + l.local_endpoint().to_string());
    println("{}", ch.call<hello, hello>("/demo.Greeter/Hello", {"Ann"})->name);
    net::grpc::context none;
    println("{}", static_cast<bool>(none));
    srv.close();
}
```

Output:

```text
/demo.Greeter/Hello
false
```

## See also

- [server](../server/README.md): the handlers that get one
- [sgcl::net::grpc::context](README.md)
