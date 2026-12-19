[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [csp](README.md)

# sgcl::net::http::csp::csp

```cpp
explicit csp(const csp_options& o = {});
```

Makes the middleware of a policy ([csp_options](../csp_options.md)): the strict CSP of the recipe by default, sent as
`Content-Security-Policy`. The policy is split at its `{nonce}`s here, once.

## Parameters

| Parameter | Description |
|---|---|
| `o` | the policy, whether it only reports, its report-to name |

## Complexity

Linear in the policy.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/http.h>

using namespace sgcl;

int main() {
    net::http::server srv;
    srv.use(net::http::csp({.policy = "style-src 'nonce-{nonce}'; script-src 'nonce-{nonce}'"}));
    srv.route("GET /", [](net::http::request req, net::http::response_writer w) {
        w.write(req.csp_nonce());
    });
    net::http::response_recorder first, second;
    first.serve(srv, net::http::test_request("GET", "/"));
    second.serve(srv, net::http::test_request("GET", "/"));
    string policy = first.header("Content-Security-Policy");
    println("{}", policy.replace(first.body().as_string_view(), "N"));
    println("{}", first.body() != second.body());
}
```

Output:

```text
style-src 'nonce-N'; script-src 'nonce-N'
true
```

## See also

- [csp](README.md)
