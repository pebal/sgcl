[sgcl](../../README.md) › [net](../README.md) › [http](README.md) › [real_ip](real_ip/README.md) › options

# sgcl::net::http::real_ip::options

```cpp
#include <sgcl/net/http/middleware.h>   // or <sgcl/net/http.h>

namespace sgcl::net::http {
    class real_ip {
    public:
        struct options {
            net::ip_set trusted;
            bool forwarded = false;
            bool x_forwarded_for = true;
            string header;
        };
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::http::real_ip::options` is whom a [real_ip](real_ip/README.md) believes, and what it reads: one field,
the first of `header`, `forwarded` and `x_forwarded_for` that is set; the others are not looked at, even when that
one is missing from a request.

## Member objects

| Member | Description |
|---|---|
| `trusted` | the proxies whose fields are believed ([ip_set](../ip_set/README.md)); empty by default: none, nothing changes |
| `forwarded` | RFC 7239's `Forwarded` read instead of `X-Forwarded-For`, for proxies that write it; false by default |
| `x_forwarded_for` | `X-Forwarded-For` read; true by default |
| `header` | a field of one's own read instead of both (`X-Real-IP`, `CF-Connecting-IP`), a list as `X-Forwarded-For` is; none by default |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::http::real_ip::options o;
    o.trusted = net::ip_set("192.0.2.0/24");
    o.header = "CF-Connecting-IP";
    net::http::server srv;
    srv.use(net::http::real_ip(o));
    srv.route("/", [](net::http::request r, net::http::response_writer w) {
        w.write(r.remote_endpoint().address().to_string() + "\n");
    });
    auto req = net::http::test_request("GET", "/");
    req.set_header("CF-Connecting-IP", "2001:db8::42");
    req.set_header("X-Forwarded-For", "198.51.100.9");
    net::http::response_recorder rec;
    rec.serve(srv, req);
    print("{}", rec.body());
}
```

Output:

```text
2001:db8::42
```

## See also

- [real_ip](real_ip/README.md)
