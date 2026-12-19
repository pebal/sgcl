[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [security_headers](README.md)

# sgcl::net::http::security_headers::security_headers

```cpp
security_headers();                             // (1)
explicit security_headers(const options& o);    // (2)
```

1. The defaults of [options](../security_headers-options.md): HSTS of a year with includeSubDomains (over TLS), a
   CSP of `default-src 'self'; base-uri 'self'; frame-ancestors 'none'; object-src 'none'`, `X-Frame-Options: DENY`,
   `nosniff`, `Referrer-Policy: strict-origin-when-cross-origin`, `Cross-Origin-Opener-Policy` and
   `-Resource-Policy: same-origin`.
2. The headers of the options; an empty one sends nothing.

## Parameters

| Parameter | Description |
|---|---|
| `o` | the headers and their values |

## Complexity

Linear in the options.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/http.h>

using namespace sgcl;

int main() {
    net::http::security_headers::options o;
    o.content_security_policy = "default-src 'self' https://cdn.example";
    o.frame_options = "";
    net::http::server srv;
    srv.use(net::http::security_headers(o));
    srv.route("/", [](net::http::request, net::http::response_writer w) { w.write("hi"); });
    net::http::response_recorder rec;
    rec.serve(srv, net::http::test_request("GET", "/"));
    println("{}", rec.header("Content-Security-Policy"));
    println("[{}] [{}]", rec.header("X-Frame-Options"), rec.header("Strict-Transport-Security"));
}
```

Output:

```text
default-src 'self' https://cdn.example
[] []
```

## See also

- [security_headers::options](../security_headers-options.md)
- [security_headers](README.md)
