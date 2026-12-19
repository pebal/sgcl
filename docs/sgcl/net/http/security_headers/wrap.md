[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [security_headers](README.md)

# sgcl::net::http::security_headers::wrap

```cpp
handler wrap(const handler& next) const;
```

The middleware around one handler, for a route of its own: what [server::use](../server/use.md) does for every
request, done for the requests of that route.

## Parameters

| Parameter | Description |
|---|---|
| `next` | the handler the request goes on to |

## Return value

The handler of the middleware and `next`.

## Complexity

Constant.

## Exceptions

What the copy of a function throws.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/http.h>

using namespace sgcl;

int main() {
    net::http::server srv;
    net::http::security_headers secure;
    srv.route("/admin/", secure.wrap([](net::http::request, net::http::response_writer w) { w.write("admin"); }));
    srv.route("/", [](net::http::request, net::http::response_writer w) { w.write("open"); });
    for (const char* path : {"/admin/x", "/x"}) {
        net::http::response_recorder rec;
        rec.serve(srv, net::http::test_request("GET", path));
        println("{}: [{}]", rec.body(), rec.header("X-Content-Type-Options"));
    }
}
```

Output:

```text
admin: [nosniff]
open: []
```

## See also

- [security_headers](README.md)
