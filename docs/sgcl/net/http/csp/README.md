[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md)

# sgcl::net::http::csp

```cpp
#include <sgcl/net/http/csp.h>   // or <sgcl/net/http.h>

namespace sgcl::net::http {
    class csp;
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

A strict Content Security Policy by nonce, a [middleware](../middleware.md) (CSP Level 3 §6.7.2.3, the recipe of
Google and OWASP): each request gets a fresh nonce, the policy's header carries it, and the pages a handler renders
through [response_writer::html](../response_writer/html.md) carry it on every `<script>` and `<style>` tag of their
templates, so that a script an attacker injects into the page, which has no nonce, does not run. The handler has
nothing to do; one that writes HTML by hand takes the nonce from [request::csp_nonce](../request/csp_nonce.md). Go's
standard library has none.

## Rules

- The header is set before the handler runs: a handler that sets its own `Content-Security-Policy` wins.
- With [security_headers](../security_headers/README.md) in use, its `content_security_policy` is left empty: a browser
  enforces every policy of every header, so two headers make the stricter of each directive win. A CSP already on the
  response when the middleware runs is reported once through slog.
- A tag that the data of a template writes never gets the nonce: only the template's own text is trusted.
- A handle of one word: copies share the policy and are equal ([operator==](operator_cmp.md)), two made apart are
  not; it takes part in the atomics by its word ([atomic](../../../core/atomic-handle/README.md)).

## How it works

The policy is split at each `{nonce}` once, when the middleware is made. A request then costs 16 random bytes of
crypto's generator, their base64 (24 characters), the header's value put together and set, and the nonce kept in the
request: no lock, about a microsecond with the page's render.

## Member types

| Type | Definition |
|---|---|
| [csp_options](../csp_options.md) | the policy, report-only, report-to |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](csp.md) | the middleware of a policy |
| [wrap](wrap.md) | the middleware around one handler |

## Non-member functions

| Function | Description |
|---|---|
| [operator==, operator!=](operator_cmp.md) | checks whether two handles are the same policy |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::html_stencil page("<p>{{ name }}</p><script>init()</script>");
    net::http::server srv;
    srv.use(net::http::csp());
    srv.route("GET /", [page](net::http::request, net::http::response_writer w) {
        w.html(page, txt::object{{"name", "<script>steal()</script>"}});
    });
    net::http::response_recorder rec;
    rec.serve(srv, net::http::test_request("GET", "/"));
    string policy = rec.header("Content-Security-Policy");
    string nonce = policy.substr(policy.find("'nonce-") + 7, 24);
    println("{}", policy.replace(nonce.as_string_view(), "N"));
    println("{}", rec.body().replace(nonce.as_string_view(), "N"));
}
```

Output:

```text
script-src 'nonce-N' 'strict-dynamic' https: 'unsafe-inline'; object-src 'none'; base-uri 'none'
<p>&lt;script&gt;steal()&lt;/script&gt;</p><script nonce="N">init()</script>
```

## See also

- [csp_options](../csp_options.md)
- [request::csp_nonce](../request/csp_nonce.md)
- [security_headers](../security_headers/README.md)
- [middleware](../middleware.md)
- [sgcl::net::http](../README.md)
