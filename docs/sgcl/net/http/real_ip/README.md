[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md)

# sgcl::net::http::real_ip

```cpp
#include <sgcl/net/http/middleware.h>   // or <sgcl/net/http.h>

namespace sgcl::net::http {
    class real_ip;
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

The client's address as the trusted proxies in front of the server saw it, a [middleware](../middleware.md): nginx's
`real_ip`, chi's `RealIP`, Express's `trust proxy`. For a request whose connection comes from a trusted proxy,
`X-Forwarded-For` — or the one field the [options](../real_ip-options.md) name instead, RFC 7239's `Forwarded` or a
field of one's own — is read from its right end: the trusted proxies' own addresses passed over, the first address not
trusted becomes the request's [remote_endpoint](../request/remote_endpoint.md) — and so the access log's, a
[rate_limit](../rate_limit/README.md)'s, a handler's.

## Rules

- A request from an address not trusted is left as it came: a client cannot claim an address by sending the field
  itself.
- One field is read, the one the settings name, and no other when it is missing: a proxy that appends to
  `X-Forwarded-For` (nginx, the load balancers of AWS, Google and Cloudflare) passes a client's own `Forwarded`
  through untouched, so a fallback by which field is present would let the client choose. `Forwarded` is read only
  when the options ask for it, behind proxies that write it.
- A list of only trusted addresses gives its leftmost; `unknown` or an obfuscated name ends the trail at the last
  address known before it.
- `X-Forwarded-For` gives no port: the endpoint's port is 0; `Forwarded` may name one.
- Behind a load balancer of the PROXY protocol ([proxy_protocol::listen](../../proxy_protocol/listen.md)) the
  connection's address is the client's already; real_ip is for the proxies of HTTP.
- A handle of one word: copies share the settings.

## Member types

| Type | Definition |
|---|---|
| [options](../real_ip-options.md) | the trusted proxies, the fields read |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](real_ip.md) | the middleware of the trusted proxies |
| [wrap](wrap.md) | the middleware around one handler |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::http::server srv;
    srv.use(net::http::real_ip(net::ip_set("192.0.2.0/24")));
    srv.route("/", [](net::http::request r, net::http::response_writer w) {
        w.write(r.remote_endpoint().address().to_string() + "\n");
    });
    auto req = net::http::test_request("GET", "/");   // from 192.0.2.1
    req.set_header("X-Forwarded-For", "198.51.100.9, 192.0.2.50");
    net::http::response_recorder rec;
    rec.serve(srv, req);
    print("{}", rec.body());
}
```

Output:

```text
198.51.100.9
```

## See also

- [real_ip::options](../real_ip-options.md)
- [ip_set](../../ip_set/README.md)
- [reverse_proxy](../reverse_proxy/README.md): the fields' writer
- [middleware](../middleware.md)
