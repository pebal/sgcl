[sgcl](../../README.md) › [net](../README.md) › [oidc](README.md) › [bearer_auth](bearer_auth/README.md) › options

# sgcl::net::oidc::bearer_auth::options

```cpp
#include <sgcl/net/oidc/bearer_auth.h>   // or <sgcl/net/oidc.h>

namespace sgcl::net::oidc {
    class bearer_auth {
    public:
        struct options {
            string audience;
            vector<string> scopes;
            duration leeway = std::chrono::minutes(1);
            bool require_jwt_type = true;
            string realm;
            duration introspection_cache = duration::zero();
        };
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::oidc::bearer_auth::options` is what a [bearer_auth](bearer_auth/README.md) asks of a token.

## Member objects

| Member | Description |
|---|---|
| `audience` | the resource's identifier: a JWT's `aud` must hold it (RFC 9068 §4), required for JWTs; an introspected token's when its answer names one |
| `scopes` | every scope the requests need in the token's `scope`; empty by default: none |
| `leeway` | the clocks' skew allowed for `exp`, `nbf` and `iat`; a minute by default |
| `require_jwt_type` | a JWT's `typ` must be `at+jwt` (RFC 9068 §2.1), so that an ID token is not taken for an access token; true by default |
| `realm` | the challenge's realm; empty by default: none |
| `introspection_cache` | an active introspection answer kept this long, never past its `exp`; zero by default: every request asks. `duration::max()` keeps an answer to its `exp`, and one without `exp` until the process ends or the cache starts over at its 10000 answers |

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
    srv.use(net::oidc::bearer_auth(crypto::jose::jwk_set({key.public_key()}), "https://login.example", o));
    srv.route("/orders", [](net::http::request r, net::http::response_writer w) {
        w.write("orders of " + r.authenticated_user() + "\n");
    });
    for (const char* scope : {"orders:read profile", "profile"}) {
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

- [bearer_auth](bearer_auth/README.md)
