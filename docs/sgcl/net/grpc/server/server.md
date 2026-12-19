[sgcl](../../../README.md) › [net](../../README.md) › [grpc](../README.md) › [server](README.md)

# sgcl::net::grpc::server::server

```cpp
server();                                // (1)
explicit server(const options& o);       // (2)
server(const server& other) noexcept;    // (3), implicitly declared
```

1. A server with no method and the default [options](../server-options.md): gRPC-Web taken, no health or reflection
   service, messages up to 4 MB.
2. A server with the options: the limits, the [health](../health_status.md) service (the server as a whole serving),
   reflection, gRPC-Web, the calls of a connection at once.
3. A handle of the same server as `other`: its methods, its calls, its listeners.

## Parameters

| Parameter | Description |
|---|---|
| `o` | the options |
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
    net::grpc::server srv({.health = true});
    srv.unary<hello, hello>("/demo.Greeter/Hello", [](net::grpc::context, hello h) {
        return hello{"hello, " + h.name};
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    net::grpc::channel ch("http://" + l.local_endpoint().to_string());
    println("{}", ch.call<hello, hello>("/demo.Greeter/Hello", {"Ann"})->name);
    println("{}", net::grpc::check_health(ch).has_value());
    srv.close();
}
```

Output:

```text
hello, Ann
true
```

## See also

- [options](../server-options.md)
- [sgcl::net::grpc::server](README.md)
