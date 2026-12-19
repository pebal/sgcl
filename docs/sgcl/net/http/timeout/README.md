[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md)

# sgcl::net::http::timeout

```cpp
#include <sgcl/net/http/middleware.h>   // or <sgcl/net/http.h>

namespace sgcl::net::http {
    class timeout;
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

A handler's time bounded, a [middleware](../middleware.md), Go's `http.TimeoutHandler`: a handler that has not ended
within the limit is answered 503 Service Unavailable with the message, and its request's [stop](../request/stop.md)
is requested, so that what it waits on — a query of a database, a request to another service, a sleep — is
cancelled. The handler writes into a buffer of its own, copied whole to the response when it ends in time.

## Rules

- A handler under it cannot stream (a flush sends nothing) nor hijack its connection, as in Go.
- What a handler writes after the limit goes nowhere; a handler that ignores its stop runs on to its end.
- The server closing the connection stops the handler too.
- A handle of one word.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](timeout.md) | the middleware of a limit and a message |
| [wrap](wrap.md) | a handler bounded |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/http.h>

using namespace sgcl;
using namespace std::chrono_literals;

int main() {
    net::http::server srv;
    srv.route("/work", net::http::timeout(50ms).wrap(
                           [](net::http::request r, net::http::response_writer w) -> async::task<> {
                               co_await async::select(r.stop().on_stop([] {}),
                                                      async::timeout(clock::now() + 10s, [] {}));
                               println("stopped: {}", r.stop().stop_requested());
                           }));
    net::http::response_recorder rec;
    rec.serve(srv, net::http::test_request("GET", "/work"));
    println("{}", rec.status());
}
```

Sample output:

```text
503
stopped: true
```

## See also

- [request::stop](../request/stop.md)
- [server](../server/README.md): `read_timeout`, `write_timeout`, `write_idle_timeout`
- [middleware](../middleware.md)
