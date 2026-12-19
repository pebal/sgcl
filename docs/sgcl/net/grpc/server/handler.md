[sgcl](../../../README.md) › [net](../../README.md) › [grpc](../README.md) › [server](README.md)

# sgcl::net::grpc::server::handler

```cpp
http::handler handler() const;
```

Returns the server as an [http::handler](../../http/handler/README.md), Go's `grpc.Server.ServeHTTP`: given to an
[http::server](../../http/server/README.md) as its `not_found`, or on `POST /package.Service/` routes, the gRPC calls
and gRPC-Web share the port, the TLS and the middleware (a log, a CORS policy for gRPC-Web in browsers) with REST.
That server's settings are its own: `h2c` on for gRPC over a plain port, and its `max_body_bytes` (32 MB) bounds a
call's whole stream, where [serve](serve.md) sets none.

## Parameters

None.

## Return value

The handler.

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
#include <sgcl/net/http.h>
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
    net::http::server web;
    web.h2c = true;
    web.route("GET /status", [](net::http::request, net::http::response_writer w) {
        w.write("ok\n");
    });
    web.not_found(srv.handler());
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(web.async_serve(l));
    string base = "http://" + l.local_endpoint().to_string();

    net::grpc::channel ch(base);
    println("{}", ch.call<hello, hello>("/demo.Greeter/Hello", {"Ann"})->name);
    net::http::client rest;
    print("{}", *rest.get(base + "/status")->text());
    web.close();
}
```

Output:

```text
hello, Ann
ok
```

## See also

- [serve](serve.md): the server's own HTTP server
- [http::server::not_found](../../http/server/not_found.md)
- [sgcl::net::grpc::server](README.md)
