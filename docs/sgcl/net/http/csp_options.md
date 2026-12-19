[sgcl](../../README.md) › [net](../README.md) › [http](README.md)

# sgcl::net::http::csp_options

```cpp
#include <sgcl/net/http/csp.h>   // or <sgcl/net/http.h>

namespace sgcl::net::http {
    struct csp_options {
        string policy = "script-src 'nonce-{nonce}' 'strict-dynamic' https: 'unsafe-inline'; "
                        "object-src 'none'; base-uri 'none'";
        bool report_only = false;
        string report_to;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::http::csp_options` is the Content Security Policy a [csp](csp/README.md) middleware sends and how: a plain
struct, its fields set by name.

## Member objects

| Member | Description |
|---|---|
| `policy` | the policy; `{nonce}` is replaced by the request's nonce wherever it stands. The default is the strict CSP of Google's and OWASP's recipe: scripts run only with the nonce, `'strict-dynamic'` lets the scripts a nonced script loads run, and `https:` and `'unsafe-inline'` are what a browser before CSP 3 falls back to (one of CSP 3 ignores them beside a nonce and `'strict-dynamic'`); no plugins, no `<base>` |
| `report_only` | `Content-Security-Policy-Report-Only` in place of `Content-Security-Policy`: the browser reports what the policy would block and blocks nothing, the way to try a policy on a site; `false` by default |
| `report_to` | a name of the program's `Reporting-Endpoints` field, added to the policy as `; report-to <name>`; empty, the default: none |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/http.h>

using namespace sgcl;

int main() {
    net::http::server srv;
    srv.use(net::http::csp({.policy = "default-src 'self'; script-src 'nonce-{nonce}'",
                            .report_only = true,
                            .report_to = "csp"}));
    srv.route("GET /", [](net::http::request, net::http::response_writer w) { w.write("ok"); });
    net::http::response_recorder rec;
    rec.serve(srv, net::http::test_request("GET", "/"));
    string policy = rec.header("Content-Security-Policy-Report-Only");
    println("{}", policy.replace(policy.substr(policy.find("'nonce-") + 7, 24).as_string_view(), "N"));
}
```

Output:

```text
default-src 'self'; script-src 'nonce-N'; report-to csp
```

## See also

- [csp](csp/README.md)
- [sgcl::net::http](README.md)
