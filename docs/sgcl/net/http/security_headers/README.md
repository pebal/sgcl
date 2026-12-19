[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md)

# sgcl::net::http::security_headers

```cpp
#include <sgcl/net/http/middleware.h>   // or <sgcl/net/http.h>

namespace sgcl::net::http {
    class security_headers;
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

The response headers of a hardened site, a [middleware](../middleware.md): Node's helmet, Go's unrolled/secure.
`Strict-Transport-Security` (RFC 6797), sent over TLS only, where it means something; `Content-Security-Policy`;
`X-Frame-Options`; `X-Content-Type-Options: nosniff`; `Referrer-Policy`; `Cross-Origin-Opener-Policy`,
`-Embedder-Policy` and `-Resource-Policy`; `Permissions-Policy`. Go's standard library has none.

## Rules

- The headers are set before the handler runs: a handler that sets one of them wins.
- An empty option sends no header.
- A handle of one word: copies share the settings.

## Member types

| Type | Definition |
|---|---|
| [options](../security_headers-options.md) | the headers and their values |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](security_headers.md) | the middleware of the options, or of the defaults |
| [wrap](wrap.md) | the middleware around one handler |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/http.h>

using namespace sgcl;

int main() {
    net::http::server srv;
    srv.use(net::http::security_headers());
    srv.route("/", [](net::http::request, net::http::response_writer w) { w.write("hi"); });
    net::http::response_recorder rec;
    rec.serve(srv, net::http::test_request("GET", "/"));
    for (const char* h : {"X-Frame-Options", "X-Content-Type-Options", "Referrer-Policy"}) {
        println("{}: {}", h, rec.header(h));
    }
}
```

Output:

```text
X-Frame-Options: DENY
X-Content-Type-Options: nosniff
Referrer-Policy: strict-origin-when-cross-origin
```

## See also

- [security_headers::options](../security_headers-options.md)
- [csp](../csp/README.md): a strict policy by nonce, with `content_security_policy` left empty
- [cors](../cors/README.md)
- [middleware](../middleware.md)
