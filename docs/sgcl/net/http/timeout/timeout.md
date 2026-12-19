[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [timeout](README.md)

# sgcl::net::http::timeout::timeout

```cpp
explicit timeout(duration limit, const string& message = "Service Unavailable");
```

The middleware that bounds a handler's time to `limit`: a handler that has not ended by then is answered 503 with
`message` as text/plain, and its request's [stop](../request/stop.md) is requested.

## Parameters

| Parameter | Description |
|---|---|
| `limit` | the time a handler has |
| `message` | the body of the 503 |

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/http.h>

using namespace sgcl;

using namespace std::chrono_literals;

int main() {
    net::http::server srv;
    srv.route("/slow", net::http::timeout(100ms, "Too slow").wrap(
                           [](net::http::request r, net::http::response_writer w) -> async::task<> {
                               co_await async::sleep(10s);
                               w.write("never");
                           }));
    net::http::response_recorder rec;
    rec.serve(srv, net::http::test_request("GET", "/slow"));
    print("{} {}", rec.status(), rec.body());
}
```

Output:

```text
503 Too slow
```

## See also

- [wrap](wrap.md)
- [timeout](README.md)
