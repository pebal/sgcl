[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [timeout](README.md)

# sgcl::net::http::timeout::wrap

```cpp
handler wrap(const handler& next) const;
```

The handler `next` bounded: run on a buffer of its own, its response copied whole to the real one when it ends in
time; a 503 when it does not, its request's stop requested and what it writes afterwards kept from the client.

## Parameters

| Parameter | Description |
|---|---|
| `next` | the handler to bound |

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

using namespace std::chrono_literals;

int main() {
    net::http::server srv;
    net::http::timeout five_seconds(5s);
    srv.route("/quick", five_seconds.wrap([](net::http::request, net::http::response_writer w) {
        w.set_header("X-Done", "yes");
        w.write("quick\n");
    }));
    net::http::response_recorder rec;
    rec.serve(srv, net::http::test_request("GET", "/quick"));
    print("{} {} {}", rec.status(), rec.header("X-Done"), rec.body());
}
```

Output:

```text
200 yes quick
```

## See also

- [timeout](README.md)
