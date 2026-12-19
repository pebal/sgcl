[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [csp](README.md)

# sgcl::net::http::csp::wrap

```cpp
handler wrap(const handler& next) const;
```

The middleware around one handler, for the routes that answer pages: their requests get a nonce and the policy's
header, the others neither.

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
    net::http::csp policy;
    net::http::server srv;
    srv.route("GET /page", policy.wrap([](net::http::request, net::http::response_writer w) {
        w.write("page");
    }));
    srv.route("GET /api", [](net::http::request, net::http::response_writer w) { w.write("{}"); });
    for (const char* target : {"/page", "/api"}) {
        net::http::response_recorder rec;
        rec.serve(srv, net::http::test_request("GET", target));
        println("{} {}", target, !rec.header("Content-Security-Policy").empty());
    }
}
```

Output:

```text
/page true
/api false
```

## See also

- [server::use](../server/use.md)
- [csp](README.md)
