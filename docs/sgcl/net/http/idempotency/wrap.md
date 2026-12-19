[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [idempotency](README.md)

# sgcl::net::http::idempotency::wrap

```cpp
handler wrap(const handler& next) const;
```

The middleware around one handler, for the routes whose effects must happen once: a payment, an order. Routes wrapped
by one value share its store; a key is per operation (its method and request-target) all the same. Wrapped inside the
program's authentication, it sees only the requests the authentication let in.

## Parameters

| Parameter | Description |
|---|---|
| `next` | the handler the request goes on to |

## Return value

The handler of the middleware and `next`.

## Complexity

Constant.

## Exceptions

What the copy of a function throws.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/http.h>

using namespace sgcl;

int main() {
    net::http::idempotency once({.scope = [](const net::http::request& req) {
        return req.authenticated_user();
    }});
    net::http::basic_auth auth("shop", [](const string& user, string_view password) {
        return password == "pw";
    });
    net::http::server srv;
    auto pay = [](net::http::request req, net::http::response_writer w) {
        w.write("paid by " + req.authenticated_user());
    };
    srv.route("POST /pay", auth.wrap(once.wrap(pay)));
    for (const char* password : {"wrong", "pw", "pw"}) {
        auto req = net::http::test_request("POST", "/pay", "10");
        req.set_basic_auth("ann", password);
        req.set_header("Idempotency-Key", "\"p-1\"");
        net::http::response_recorder rec;
        rec.serve(srv, req);
        string replayed = rec.header("Idempotent-Replayed").empty() ? "" : " (replayed)";
        println("{} {}{}", rec.status(), rec.status() == 200 ? rec.body() : string("-"), replayed);
    }
}
```

Output:

```text
401 -
200 paid by ann
200 paid by ann (replayed)
```

## See also

- [server::use](../server/use.md)
- [idempotency](README.md)
