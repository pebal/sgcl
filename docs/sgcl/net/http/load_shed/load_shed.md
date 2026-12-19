[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [load_shed](README.md)

# sgcl::net::http::load_shed::load_shed

```cpp
explicit load_shed(const load_shed_options& o = {});
```

Makes the middleware of a target, an interval and a priority function ([load_shed_options](../load_shed_options.md)):
5 ms and 100 ms, every request normal, by default. A target below 0 is 0, an interval below a microsecond is one.

## Parameters

| Parameter | Description |
|---|---|
| `o` | the target, the interval, the priority, the seconds of `Retry-After` |

## Complexity

Constant.

## Exceptions

What the copy of the priority function throws.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/http.h>

using namespace std::chrono_literals;
using namespace sgcl;

int main() {
    net::http::load_shed shedder({.target = 10ms, .interval = 100ms});
    net::http::server srv;
    srv.use(shedder);
    srv.route("GET /", [](net::http::request, net::http::response_writer w) { w.write("ok"); });
    net::http::response_recorder rec;
    rec.serve(srv, net::http::test_request("GET", "/"));
    println("{}", rec.status());
}
```

Output:

```text
200
```

## See also

- [load_shed](README.md)
