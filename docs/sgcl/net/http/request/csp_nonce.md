[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [request](README.md)

# sgcl::net::http::request::csp_nonce

```cpp
string csp_nonce() const noexcept;
```

Returns the nonce of the page's Content Security Policy that the [csp](../csp/README.md) middleware made for this
request: 24 characters of base64, new for each request, for the `nonce="…"` of a `<script>` or `<style>` tag a handler
writes by hand. A page rendered by [response_writer::html](../response_writer/html.md) has it in its tags already.
`""` when no csp middleware ran before the handler.

## Parameters

None.

## Return value

The nonce, or `""`.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/http.h>

using namespace sgcl;

int main() {
    net::http::server srv;
    srv.use(net::http::csp());
    srv.route("GET /", [](net::http::request req, net::http::response_writer w) {
        w.set_header("Content-Type", "text/html");
        w.write("<script nonce=\"" + req.csp_nonce() + "\">start()</script>");
    });
    net::http::response_recorder rec;
    rec.serve(srv, net::http::test_request("GET", "/"));
    string policy = rec.header("Content-Security-Policy");
    string nonce = policy.substr(policy.find("'nonce-") + 7, 24);
    println("{} {}", nonce.size(), rec.body().contains(nonce));
}
```

Output:

```text
24 true
```

## See also

- [csp](../csp/README.md): the middleware that makes it
- [sgcl::net::http::request](README.md)
