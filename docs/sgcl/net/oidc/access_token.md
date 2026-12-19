[sgcl](../../README.md) › [net](../README.md) › [oidc](README.md)

# sgcl::net::oidc::access_token

```cpp
#include <sgcl/net/oidc/bearer_auth.h>   // or <sgcl/net/oidc.h>

namespace sgcl::net::oidc {
    struct access_token {
        string subject;
        string client_id;
        string issuer;
        vector<string> audience;
        vector<string> scopes;
        optional<time::datetime> expiry;
        encoding::json claims;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::oidc::access_token` is the access token a [bearer_auth](bearer_auth/README.md) let a request in by
(RFC 9068 §2.2, RFC 7662 §2.2), [access_token_of](access_token_of.md)'s answer.

## Member objects

| Member | Description |
|---|---|
| `subject` | `sub`: the user, or the client for a token of its own |
| `client_id` | the client the token was issued to |
| `issuer` | `iss` |
| `audience` | `aud` |
| `scopes` | `scope`, split at its spaces |
| `expiry` | `exp` |
| `claims` | every claim; of introspection, its whole answer |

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
        auto t = net::oidc::access_token_of(r);
        w.write(t->client_id + " for " + t->subject + ", " + to_string(t->scopes.size()) + " scopes\n");
    });
    for (const char* scope : {"orders:read profile"}) {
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
200 app for ann, 2 scopes
```

## See also

- [access_token_of](access_token_of.md)
- [bearer_auth](bearer_auth/README.md)
