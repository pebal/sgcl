[sgcl](../../../README.md) › [net](../../README.md) › [grpc](../README.md) › [client_call](README.md)

# sgcl::net::grpc::client_call\<Req, Resp\>::operator bool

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

async::task<expected<void, net::grpc::error>> echo_each(net::grpc::context,
                                                        async::channel<hello> in,
                                                        async::channel<hello> out) {
    while (auto m = co_await in.receive()) {
        co_await out.send(hello{"echo " + m->name});
    }
    co_return expected<void, net::grpc::error>();
}

int main() {
    net::grpc::client_call<hello, hello> none;
    println("{}", static_cast<bool>(none));
    net::grpc::server srv;
    srv.bidi_streaming<hello, hello>("/demo.Echo/Chat", echo_each);
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    net::grpc::channel ch("http://" + l.local_endpoint().to_string());
    auto call = ch.bidi_stream<hello, hello>("/demo.Echo/Chat");
    println("{}", static_cast<bool>(call));
    call.cancel();
    srv.close();
}
```

Output:

```text
false
true
```

## See also

- [(constructor)](client_call.md)
- [sgcl::net::grpc::client_call](README.md)
