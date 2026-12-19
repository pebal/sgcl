[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [real_ip](README.md)

# sgcl::net::http::real_ip::wrap

```cpp
handler wrap(const handler& next) const;
```

The middleware around one handler: the request's [remote_endpoint](../request/remote_endpoint.md) set to the client
the trusted proxies name before `next` runs. [server::use](../server/use.md) does it for every request, before the
access log and a rate limit read the address.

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
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::http::server srv;
    net::http::real_ip trust({.trusted = net::ip_set("192.0.2.0/24"), .forwarded = true});
    srv.route("/", trust.wrap([](net::http::request r, net::http::response_writer w) {
        w.write(r.remote_endpoint().address().to_string() + "\n");
    }));
    auto req = net::http::test_request("GET", "/");
    req.set_header("Forwarded", "for=\"[2001:db8::7]:4711\";proto=https");
    net::http::response_recorder rec;
    rec.serve(srv, req);
    print("{}", rec.body());
}
```

Output:

```text
2001:db8::7
```

## See also

- [real_ip](README.md)
