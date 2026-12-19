[sgcl](../../../README.md) › [net](../../README.md) › [grpc](../README.md) › [context](README.md)

# sgcl::net::grpc::context::deadline

```cpp
time_point deadline() const;
```

Returns the call's deadline as a point of the module's clock: the time it came plus its `grpc-timeout`, `time_point()` for a call without one. A handler that calls another service passes what is left on: `{.timeout = ctx.deadline() - sgcl::clock::now()}`.

## Parameters

None.

## Return value

The deadline, or `time_point()`.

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
using namespace std::chrono_literals;

struct hello {
    string name;

    void describe(field_list& f) {
        f.add("name", name).number(1);
    }
};

int main() {
    net::grpc::server srv;
    srv.unary<hello, hello>("/demo.Greeter/Hello", [](net::grpc::context ctx, hello h) {
        bool has = ctx.deadline() != time_point();
        return hello{has ? "a deadline" : "no deadline"};
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    net::grpc::channel ch("http://" + l.local_endpoint().to_string());
    println("{}", ch.call<hello, hello>("/demo.Greeter/Hello", {"Ann"})->name);
    println("{}", ch.call<hello, hello>("/demo.Greeter/Hello", {"Ann"}, {.timeout = 5s})->name);
    srv.close();
}
```

Output:

```text
no deadline
a deadline
```

## See also

- [stop](stop.md): stopped at it
- [sgcl::net::grpc::context](README.md)
