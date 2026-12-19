[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [idempotency](README.md)

# sgcl::net::http::idempotency::idempotency

```cpp
explicit idempotency(const idempotency_options& o = {});
```

Makes the middleware and its store ([idempotency_options](../idempotency_options.md)): `POST` and `PATCH` with an
optional key, kept 24 hours, 100 000 keys and 256 MiB at most, 1000 keys a client, by default. The store is made empty
here.

## Parameters

| Parameter | Description |
|---|---|
| `o` | the methods, whether a key is required, the lifetime, the bounds, the scope, the documentation |

## Complexity

Constant.

## Exceptions

What the copies of the options' strings and function throw.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/http.h>

using namespace sgcl;

int main() {
    net::http::idempotency once({.required = true});
    net::http::server srv;
    srv.route("POST /orders", once.wrap([](net::http::request, net::http::response_writer w) {
        w.write("made");
    }));
    for (const char* key : {"", "token-without-quotes", "\"a1\""}) {
        auto req = net::http::test_request("POST", "/orders", "{}");
        if (*key) {
            req.set_header("Idempotency-Key", key);
        }
        net::http::response_recorder rec;
        rec.serve(srv, req);
        string body = rec.body();
        println("{} {}", rec.status(),
                rec.status() == 200 ? body : net::http::problem::parse(body)->title);
    }
}
```

Output:

```text
400 Idempotency-Key is missing
400 Idempotency-Key is malformed
200 made
```

## See also

- [idempotency](README.md)
