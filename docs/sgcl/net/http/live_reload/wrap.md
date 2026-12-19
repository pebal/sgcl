[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [live_reload](README.md)

# sgcl::net::http::live_reload::wrap

```cpp
handler wrap(const handler& next) const;
```

The middleware around one handler: its pages get the script, and a GET of the endpoint routed to it is the event
stream. A program that wraps its pages this way routes the endpoint to a wrapped handler too.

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
    net::http::live_reload reload({.watch = {}});
    auto page = [](net::http::request, net::http::response_writer w) {
        w.set_header("Content-Type", "text/html");
        w.write("<body>page</body>");
    };
    net::http::server srv;
    srv.route("GET /page", reload.wrap(page));
    srv.route("GET /plain", page);
    for (const char* target : {"/page", "/plain"}) {
        net::http::response_recorder rec;
        rec.serve(srv, net::http::test_request("GET", target));
        println("{} {}", target, rec.body().contains("EventSource"));
    }
}
```

Output:

```text
/page true
/plain false
```

## See also

- [server::use](../server/use.md)
- [live_reload](README.md)
