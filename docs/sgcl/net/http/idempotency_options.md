[sgcl](../../README.md) › [net](../README.md) › [http](README.md)

# sgcl::net::http::idempotency_options

```cpp
#include <sgcl/net/http/idempotency.h>   // or <sgcl/net/http.h>

namespace sgcl::net::http {
    struct idempotency_options {
        bool required = false;
        vector<string> methods = {string("POST"), string("PATCH")};
        duration keep = std::chrono::hours(24);
        size_t max_keys = 100000;
        size_t max_keys_per_client = 1000;
        uint64_t max_bytes = uint64_t(256) << 20;
        uint64_t max_response = uint64_t(1) << 20;
        function<string(const request&)> scope;
        string documentation;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::http::idempotency_options` is how an [idempotency](idempotency/README.md) middleware takes its keys and how
much it keeps: a plain struct, its fields set by name.

## Member objects

| Member | Description |
|---|---|
| `required` | a request of the methods without an `Idempotency-Key` is answered 400 (a problem); `false` by default: it passes untouched |
| `methods` | the methods the middleware takes; others pass untouched. `POST` and `PATCH` by default |
| `keep` | how long a key's response is kept after its answer; 24 hours by default |
| `max_keys` | the answered keys kept at most, the least recently used given up first; 100 000 by default. With `max_bytes` it sets what a key weighs besides its response, `max_bytes / max_keys` |
| `max_keys_per_client` | the answered keys one client (one scope) keeps at most, and that share of `max_bytes` (`max_bytes / max_keys` a key, the share's keys times that): past either, the client's own oldest key is given up, never another client's; 1000 by default |
| `max_bytes` | what the answered keys weigh together: each its response's bytes, body and fields, plus `max_bytes / max_keys`; 256 MiB by default. Bytes of the responses, not the memory allocated for them: see [idempotency](idempotency/README.md#how-it-works) |
| `max_response` | a response larger than this is not kept: its key is let go of, and a repeat runs again; 1 MiB by default |
| `scope` | whose key it is: a function of the program's (the authenticated user's id). None, the default: the SHA-256 of the `Authorization` (a request's secret, [set_authorization](request/set_authorization.md), else its field), else the client's address without its port. Required behind a reverse proxy |
| `documentation` | the URI of the program's documentation of its keys: the type of the middleware's problems and a `Link` to it with `rel="describedby"` (draft-07 §2.7); empty, the default: `about:blank` |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/http.h>

using namespace sgcl;

int main() {
    net::http::idempotency once({.required = true,
                                 .documentation = "https://example.com/docs/idempotency"});
    net::http::server srv;
    srv.route("POST /payments", once.wrap([](net::http::request, net::http::response_writer w) {
        w.write("paid");
    }));
    net::http::response_recorder rec;
    rec.serve(srv, net::http::test_request("POST", "/payments", "amount=10"));
    println("{} {}", rec.status(), rec.header("Link"));
    println("{}", rec.body());
}
```

Output:

```text
400 <https://example.com/docs/idempotency>; rel="describedby"; type="text/html"
{"type":"https://example.com/docs/idempotency","title":"Idempotency-Key is missing","status":400,"detail":"This operation requires an Idempotency-Key field."}
```

## See also

- [idempotency](idempotency/README.md)
- [sgcl::net::http](README.md)
