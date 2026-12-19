[sgcl](../../README.md) › [net](../README.md) › [http](README.md)

# sgcl::net::http::load_shed_options

```cpp
#include <sgcl/net/http/load_shed.h>   // or <sgcl/net/http.h>

namespace sgcl::net::http {
    struct load_shed_options {
        duration target = std::chrono::milliseconds(5);
        duration interval = std::chrono::milliseconds(100);
        function<http::priority(const request&)> priority;
        int retry_after = 1;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::http::load_shed_options` is how a [load_shed](load_shed/README.md) decides: CoDel's two settings (RFC 8289
§4.3, §4.4), the priority of a request and what a shed request is told. A plain struct, its fields set by name.

## Member objects

| Member | Description |
|---|---|
| `target` | the queue delay a request may stand, RFC 8289's TARGET; 5 ms by default. A request whose delay is at or above it is late |
| `interval` | how long the delay must stay at or above the target before normal requests are shed, RFC 8289's INTERVAL: of the order of a request's round trip; 100 ms by default. The drops are spaced `interval / sqrt(count)` apart, and the probe of the scheduler's queue runs at most every `interval / 8`. `duration::max()` never enters the dropping state, so a normal request is never shed; a low one still is whenever its delay is at or above the target, the delay then its own from its head, since the probe's turn (`interval / 8`, about 36 years) never comes |
| `priority` | a request's [priority](priority.md); none, the default: `normal` for all |
| `retry_after` | the seconds of a shed request's `Retry-After`; 1 by default (one below 1 is 1) |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/http.h>

using namespace std::chrono_literals;
using namespace sgcl;

int main() {
    net::http::load_shed shedder({.target = 20ms, .interval = 200ms, .retry_after = 5});
    net::http::server srv;
    srv.use(shedder);
    srv.route("GET /", [](net::http::request, net::http::response_writer w) { w.write("ok"); });
    net::http::response_recorder rec;
    rec.serve(srv, net::http::test_request("GET", "/"));
    println("{} {} {}", rec.status(), rec.body(), shedder.shed());
}
```

Output:

```text
200 ok 0
```

## See also

- [load_shed](load_shed/README.md)
- [sgcl::net::http](README.md)
