[sgcl](../../../README.md) › [net](../../README.md) › [grpc](../README.md) › [context](README.md)

# sgcl::net::grpc::context::set_compress

```cpp
void set_compress(bool on) const;
```

Asks for the responses gzip'd (`grpc-encoding: gzip`), when the client says it takes gzip in `grpc-accept-encoding`, as the library's clients do; before the first message, which carries the coding in the head. Each message is compressed on its own and marked so; a client that takes no gzip gets them as they are.

## Parameters

| Parameter | Description |
|---|---|
| `on` | whether to compress |

## Return value

None.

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
        ctx.set_compress(true);
        return hello{string(1000, 'z')};
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    net::grpc::channel ch("http://" + l.local_endpoint().to_string());
    println("{}", ch.call<hello, hello>("/demo.Greeter/Hello", {"Ann"})->name.size());
    srv.close();
}
```

Output:

```text
1000
```

## See also

- [call_options](../call_options.md): a client's compressed requests
- [sgcl::net::grpc::context](README.md)
