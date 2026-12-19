[sgcl](../../../README.md) › [net](../../README.md) › [grpc](../README.md) › [error](README.md)

# sgcl::net::grpc::error::description

```cpp
string description() const noexcept;
```

Returns the error's text alone, as it went in `grpc-message` and came back decoded: the characters outside printable
ASCII (a text in Polish, a line break) travel percent-encoded and are given back as they were.

## Parameters

None.

## Return value

The text; empty when there is none.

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

struct empty {
    void describe(field_list&) {
    }
};

int main() {
    net::grpc::server srv;
    srv.unary<empty, empty>("/demo.Svc/Fail", [](net::grpc::context, empty) {
        return expected<empty, net::grpc::error>(
            unexpected(net::grpc::error(net::grpc::code::aborted, "zażółć 100%\nretry")));
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    net::grpc::channel ch("http://" + l.local_endpoint().to_string());
    auto r = ch.call<empty, empty>("/demo.Svc/Fail", {});
    println("{}", r.error().description());
    srv.close();
}
```

Output:

```text
zażółć 100%
retry
```

## See also

- [message](message.md): with the code's name
- [sgcl::net::grpc::error](README.md)
