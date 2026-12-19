[sgcl](../../../README.md) › [net](../../README.md) › [grpc](../README.md) › [server](README.md)

# sgcl::net::grpc::server::close

```cpp
void close() const;
```

Stops serving at once: every listener and connection of [serve](serve.md) closed, the stop of every call's
[context](../context/README.md) stopped; the clients' calls in progress end `unavailable` or `cancelled`.

## Parameters

None.

## Return value

None.

## Complexity

Linear in the connections.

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
    srv.unary<hello, hello>("/demo.Greeter/Hello", [](net::grpc::context, hello h) {
        return hello{"hello, " + h.name};
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    net::grpc::channel ch("http://" + l.local_endpoint().to_string());
    println("{}", ch.call<hello, hello>("/demo.Greeter/Hello", {"Ann"})->name);
    srv.close();
    println("{}", serving.wait().error().code() == net::errc::server_closed);
}
```

Output:

```text
hello, Ann
true
```

## See also

- [shutdown](shutdown.md): gracefully
- [sgcl::net::grpc::server](README.md)
