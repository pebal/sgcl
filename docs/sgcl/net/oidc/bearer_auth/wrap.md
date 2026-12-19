[sgcl](../../../README.md) › [net](../../README.md) › [oidc](../README.md) › [bearer_auth](README.md)

# sgcl::net::oidc::bearer_auth::wrap

```cpp
http::handler wrap(const http::handler& next) const;
```

The middleware around one handler, for a route of its own (a scope of its own for it): what
[server::use](../../http/server/use.md) does for every request, done for the requests of that route.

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
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net/oidc.h>

using namespace sgcl;

int main() {
    auto key = crypto::jose::jwk::generate(crypto::jose::algorithm::es256);
    crypto::jose::sign_options so;
    so.header = encoding::json::object({{"typ", "at+jwt"}});
    auto token = [&](const char* scope) {
        return crypto::jose::jwt::sign(encoding::json::object({{"iss", "https://login.example"},
                                                               {"aud", "https://api.example"},
                                                               {"sub", "ann"},
                                                               {"client_id", "app"},
                                                               {"scope", scope},
                                                               {"exp",
                                                                time::now().unix_seconds() + 300}}),
                                       key, so);
    };
    net::oidc::bearer_auth::options o;
    o.audience = "https://api.example";
    o.scopes = {"orders:read"};
    net::http::server srv;
    net::oidc::bearer_auth auth(crypto::jose::jwk_set({key.public_key()}), "https://login.example", o);
    srv.route("/orders", auth.wrap([](net::http::request r, net::http::response_writer w) {
        w.write("orders of " + r.authenticated_user() + "\n");
    }));
    srv.route("/", [](net::http::request, net::http::response_writer w) { w.write("open\n"); });
    for (const char* scope : {"orders:read", "profile"}) {
        auto req = net::http::test_request("GET", "/orders");
        req.set_bearer_token(token(scope));
        net::http::response_recorder rec;
        rec.serve(srv, req);
        print("{} {}", rec.status(), rec.status() == 200 ? rec.body() : rec.header("WWW-Authenticate") + "\n");
    }
}
```

Output:

```text
200 orders of ann
403 Bearer error="insufficient_scope", error_description="the token lacks a scope this resource needs", scope="orders:read"
```

## See also

- [bearer_auth](README.md)
