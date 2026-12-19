[sgcl](../../../README.md) › [net](../../README.md) › [grpc](../README.md) › [server](README.md)

# sgcl::net::grpc::server::use

```cpp
void use(function<async::task<expected<void, error>>(context)> check) const;
```

Adds a check run before the handler of every call, in the order added: authentication from the
[metadata](../context/metadata.md), a quota, a log line. Its error ends the call with it, the handler never called;
an exception, `internal` with the text "internal error", the exception told to the options' `on_error`. Go's interceptors, the part of them that decides before the handler.

A server with no check serves every client's call of a method it has, the health and reflection services' among
them; a check is where it refuses one, authentication first. The checks run for the methods the server has: a call of
another is answered `unimplemented` before them.

## Parameters

| Parameter | Description |
|---|---|
| `check` | the check: `(context)` returning a task of `expected<void, error>` |

## Return value

None.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/crypto.h>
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

async::task<expected<void, net::grpc::error>> require_token(net::grpc::context ctx) {
    if (ctx.metadata().get("authorization") != optional<string>("Bearer s3cret")) {
        co_return unexpected(net::grpc::error(net::grpc::code::unauthenticated, "no token"));
    }
    co_return expected<void, net::grpc::error>();
}

int main() {
    net::grpc::server srv;
    srv.unary<hello, hello>("/demo.Greeter/Hello", [](net::grpc::context, hello h) {
        return hello{"hello, " + h.name};
    });
    srv.use(require_token);
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    string target = "http://" + l.local_endpoint().to_string();
    net::grpc::channel anonymous(target);
    println("{}", anonymous.call<hello, hello>("/demo.Greeter/Hello", {"Ann"}).error().message());
    net::grpc::channel::options o;
    o.credentials = []() -> async::task<expected<crypto::secret_text, net::grpc::error>> {
        co_return crypto::secret_text("Bearer s3cret");
    };
    o.credentials_over_plaintext = true;  // a loopback without TLS
    net::grpc::channel signed_in(target, o);
    println("{}", signed_in.call<hello, hello>("/demo.Greeter/Hello", {"Ann"})->name);
    srv.close();
}
```

Output:

```text
UNAUTHENTICATED: no token
hello, Ann
```

## See also

- [context](../context/README.md): what a check reads
- [sgcl::net::grpc::server](README.md)
