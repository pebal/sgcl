[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [load_shed](README.md)

# sgcl::net::http::load_shed::wrap

```cpp
handler wrap(const handler& next) const;
```

The middleware around one handler, for the routes that may be shed: an expensive search sheds while the cheap pages
and the health check stay. Routes wrapped by one value share its state; a value of their own each judges each alone.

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
    net::http::load_shed shedder;
    net::http::server srv;
    srv.route("GET /search", shedder.wrap([](net::http::request, net::http::response_writer w) {
        w.write("found");
    }));
    srv.route("GET /health", [](net::http::request, net::http::response_writer w) {
        w.write("up");
    });
    for (const char* target : {"/search", "/health"}) {
        net::http::response_recorder rec;
        rec.serve(srv, net::http::test_request("GET", target));
        println("{} {} {}", target, rec.status(), rec.body());
    }
}
```

Output:

```text
/search 200 found
/health 200 up
```

## See also

- [server::use](../server/use.md)
- [load_shed](README.md)
