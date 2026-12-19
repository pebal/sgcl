[sgcl](../../README.md) › [net](../README.md) › [http](README.md) › [security_headers](security_headers/README.md) › options

# sgcl::net::http::security_headers::options

```cpp
#include <sgcl/net/http/middleware.h>   // or <sgcl/net/http.h>

namespace sgcl::net::http {
    class security_headers {
    public:
        struct options {
            duration hsts_max_age = std::chrono::hours(24 * 365);
            bool hsts_include_subdomains = true;
            bool hsts_preload = false;
            string content_security_policy =
                "default-src 'self'; base-uri 'self'; frame-ancestors 'none'; object-src 'none'";
            string frame_options = "DENY";
            bool content_type_nosniff = true;
            string referrer_policy = "strict-origin-when-cross-origin";
            string cross_origin_opener_policy = "same-origin";
            string cross_origin_embedder_policy;
            string cross_origin_resource_policy = "same-origin";
            string permissions_policy;
        };
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::http::security_headers::options` is which headers a [security_headers](security_headers/README.md) sends.

## Member objects

| Member | Description |
|---|---|
| `hsts_max_age` | `Strict-Transport-Security`'s max-age, over TLS only; a year by default; zero: no HSTS |
| `hsts_include_subdomains` | its includeSubDomains; true by default |
| `hsts_preload` | its preload, the preload list's ask; false by default |
| `content_security_policy` | `Content-Security-Policy`; the site's own sources by default, no plugins, not framed. Empty where a [csp](csp/README.md) sends a policy by nonce: a browser enforces the policies of both headers |
| `frame_options` | `X-Frame-Options`; `DENY` by default |
| `content_type_nosniff` | `X-Content-Type-Options: nosniff`; true by default |
| `referrer_policy` | `Referrer-Policy`; `strict-origin-when-cross-origin` by default |
| `cross_origin_opener_policy` | `Cross-Origin-Opener-Policy`; `same-origin` by default |
| `cross_origin_embedder_policy` | `Cross-Origin-Embedder-Policy` (`require-corp`, `credentialless`); none by default: it blocks what does not opt in |
| `cross_origin_resource_policy` | `Cross-Origin-Resource-Policy`; `same-origin` by default |
| `permissions_policy` | `Permissions-Policy` (`camera=(), microphone=()`); none by default |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/http.h>

using namespace sgcl;

int main() {
    net::http::security_headers::options o;
    o.permissions_policy = "camera=(), geolocation=()";
    o.cross_origin_embedder_policy = "require-corp";
    net::http::server srv;
    srv.use(net::http::security_headers(o));
    srv.route("/", [](net::http::request, net::http::response_writer w) { w.write("hi"); });
    net::http::response_recorder rec;
    rec.serve(srv, net::http::test_request("GET", "/"));
    println("{}", rec.header("Permissions-Policy"));
    println("{}", rec.header("Cross-Origin-Embedder-Policy"));
}
```

Output:

```text
camera=(), geolocation=()
require-corp
```

## See also

- [security_headers](security_headers/README.md)
