[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [webhook](../webhook.md) › [verifier](README.md)

# sgcl::net::http::webhook::verifier::verifier

```cpp
explicit verifier(const verify_options& o);
```

Makes the middleware of the options ([verify_options](../webhook-verify_options.md)): the secrets are decoded here,
once, into storage zeroed when the verifier's state is collected; the options' secrets themselves are not kept.

## Parameters

| Parameter | Description |
|---|---|
| `o` | the secrets, the keys, the tolerance, the instant |

## Complexity

Linear in the secrets and the keys.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/http.h>

using namespace sgcl;

int main() {
    net::http::webhook::verifier check({.secrets = {net::http::webhook::make_secret()}});
    net::http::server srv;
    srv.route("POST /hooks", check.wrap([](net::http::request, net::http::response_writer w) {
        w.write("ok");
    }));
    net::http::response_recorder rec;
    rec.serve(srv, net::http::test_request("POST", "/hooks", "{}"));
    println("{} {}", rec.status(), rec.header("Content-Type"));
}
```

Output:

```text
401 application/problem+json
```

## See also

- [verifier](README.md)
