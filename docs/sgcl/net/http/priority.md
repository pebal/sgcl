[sgcl](../../README.md) › [net](../README.md) › [http](README.md)

# sgcl::net::http::priority

```cpp
#include <sgcl/net/http/load_shed.h>   // or <sgcl/net/http.h>

namespace sgcl::net::http {
    enum class priority : uint8_t {
        critical,
        normal,
        low,
    };
}
```

How much a request matters to a [load_shed](load_shed/README.md) when the server is overloaded: what the
`priority` function of its [options](load_shed_options.md) says of each request, `normal` for every request without
one.

| Value | Description |
|---|---|
| `critical` | never shed, and no clock read for it: health checks, payments |
| `normal` | shed by CoDel's control law, once the queue delay has stayed above the target for an interval |
| `low` | shed whenever its queue delay is above the target, before the normal ones go: prefetches, analytics |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/http.h>

using namespace sgcl;

int main() {
    net::http::load_shed shedder({.priority = [](const net::http::request& req) {
        string path = req.url().path();
        return path == "/health" ? net::http::priority::critical
             : path.starts_with("/prefetch/") ? net::http::priority::low
                                              : net::http::priority::normal;
    }});
    net::http::server srv;
    srv.use(shedder);
    srv.route("GET /health", [](net::http::request, net::http::response_writer w) {
        w.write("up");
    });
    net::http::response_recorder rec;
    rec.serve(srv, net::http::test_request("GET", "/health"));
    println("{} {}", rec.status(), rec.body());
}
```

Output:

```text
200 up
```

## See also

- [load_shed_options](load_shed_options.md)
- [load_shed](load_shed/README.md)
