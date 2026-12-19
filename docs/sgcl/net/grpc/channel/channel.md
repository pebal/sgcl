[sgcl](../../../README.md) › [net](../../README.md) › [grpc](../README.md) › [channel](README.md)

# sgcl::net::grpc::channel::channel

```cpp
channel() noexcept;                                 // (1)
explicit channel(const string& target);             // (2)
channel(const string& target, const options& o);    // (3)
channel(const channel& other) noexcept;             // (4), implicitly declared
```

1. A handle that holds no channel: [operator bool](operator_bool.md) says `false` and `==` compares; every other
   operation throws `std::logic_error`, an async form at the call, before its task is made.
2. A channel to `target` with the default [options](../channel-options.md): `"https://host:port"` for HTTP/2 over TLS
   (ALPN `h2`, the system's roots), `"http://host:port"` for HTTP/2 by prior knowledge (h2c), as gRPC's servers take
   a plain port. Nothing is dialed yet: the first call dials, and a connection lost is dialed again by the next.
3. The same with the options: the TLS, the calls' defaults, the credentials, the limits, gRPC-Web, the HTTP client.
4. A handle of the same channel as `other`: its calls share its connections.

## Parameters

| Parameter | Description |
|---|---|
| `target` | `http://host:port` or `https://host:port`, a name or an address |
| `o` | the options |
| `other` | the handle copied |

## Complexity

Constant: nothing is dialed.

## Exceptions

- (2–3) `invalid_argument` for a target that is not `http://host:port` or `https://host:port`, a path after it included
  (the paths are the methods').

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <sgcl/net/grpc.h>
#include <sgcl/net.h>
#include <stdexcept>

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
    println("{}", static_cast<bool>(ch));
    println("{}", ch.call<hello, hello>("/demo.Greeter/Hello", {"Ann"})->name);
    try {
        net::grpc::channel wrong("grpc://localhost:50051");
    } catch (const std::invalid_argument&) {
        println("not a target");
    }
    srv.close();
}
```

Output:

```text
true
hello, Ann
not a target
```

## See also

- [options](../channel-options.md)
- [close](close.md)
- [sgcl::net::grpc::channel](README.md)
