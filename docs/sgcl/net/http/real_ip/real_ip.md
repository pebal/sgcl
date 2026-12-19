[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [real_ip](README.md)

# sgcl::net::http::real_ip::real_ip

```cpp
explicit real_ip(const net::ip_set& trusted);    // (1)
explicit real_ip(const options& o);              // (2)
```

1. The proxies in `trusted` believed, by X-Forwarded-For.
2. The [options](../real_ip-options.md): the proxies, and the one field read: X-Forwarded-For, Forwarded, or a
   field of one's own.

## Parameters

| Parameter | Description |
|---|---|
| `trusted` | the proxies' networks |
| `o` | the options |

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::http::server srv;
    srv.use(net::http::real_ip(net::ip_set("192.0.2.0/24, 10.0.0.0/8")));
    srv.route("/", [](net::http::request r, net::http::response_writer w) {
        w.write(r.remote_endpoint().to_string() + "\n");
    });
    auto req = net::http::test_request("GET", "/");  // from 192.0.2.1, a trusted proxy
    req.set_header("X-Forwarded-For", "203.0.113.5, 10.1.2.3");
    net::http::response_recorder rec;
    rec.serve(srv, req);
    print("{}", rec.body());
}
```

Output:

```text
203.0.113.5:0
```

## See also

- [real_ip::options](../real_ip-options.md)
- [real_ip](README.md)
