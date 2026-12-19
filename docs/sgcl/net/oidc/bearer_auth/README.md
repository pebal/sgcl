[sgcl](../../../README.md) › [net](../../README.md) › [oidc](../README.md)

# sgcl::net::oidc::bearer_auth

```cpp
#include <sgcl/net/oidc/bearer_auth.h>   // or <sgcl/net/oidc.h>

namespace sgcl::net::oidc {
    class bearer_auth {
    public:
        struct options;
    };
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

The resource server's side of OAuth 2.0, a [middleware](../../http/middleware.md) of [http::server](../../http/server/README.md):
a request whose `Authorization: Bearer` (RFC 6750) is an access token of the authorization server for this resource,
with every scope the route needs, goes on — the token's subject its
[authenticated_user](../../http/request/authenticated_user.md), its claims [access_token_of](../access_token_of.md);
any other is refused as RFC 6750 §3 says. A token is checked one of two ways: a JWT access token (RFC 9068) verified
with the keys of the [provider](../provider/README.md)'s JWKS, found by OIDC discovery and fetched again when a token
names a key the set lacks, or keys of the program's; or any token asked about at the authorization server's
introspection endpoint (RFC 7662). Go's standard library has none.

## Rules

- No token, or another scheme: 401 with `WWW-Authenticate: Bearer` (and its realm); a token refused: 401 with
  `error="invalid_token"` and why; a scope missing: 403 with `error="insufficient_scope"` and the scopes needed.
- A JWT needs the options' `audience` and an issuer that is not empty: the constructor throws `invalid_argument`
  without either.
- The user let in is the token's subject, or the client of a token of its own (`client_id`); a token of neither
  (an introspection's answer may name none) is refused as `invalid_token`, never let in as an empty user.
- A JWT: `typ` `at+jwt`, signed by a key of the set (never `alg: none`), `iss` the issuer, `aud` holding the
  audience, `exp` to come (RFC 9068 §4), within the leeway.
- Introspection: `active`, `aud` holding the audience when the answer names one, not expired; an active answer kept
  for `introspection_cache` when it is set.
- A handle of one word: copies share the settings, the keys and the cache.
- [close](close.md) ends the work for every copy: the introspection's secret zeroed, every request after it refused
  as `invalid_token`. The provider and the introspection config's HTTP client stay the program's to close. A
  provider's [close](../provider/close.md) refuses every JWT of a middleware made over it as `invalid_token` too.

## How it works

The introspection cache is keyed by a keyed digest of the token, never by the token: HMAC-SHA256 under 32 random
bytes drawn when the middleware is made, so the cache holds no byte of a token and a sender cannot choose its keys.
A request that reaches the cache costs one HMAC of its token (about 0.15 µs for a 43-byte token, 0.55 µs for 900
bytes), against the introspection round trip a hit saves. The cache holds at most 10000 answers; a full cache starts
over. An answer is kept for `introspection_cache`, never past the token's `exp`; an inactive answer is never kept.
The end of an answer's keep is the time it came plus `introspection_cache`, one add that saturates at the end of the
clock's count of nanoseconds (an int64, about 292 years from its origin), so a cache of `duration::max()` keeps an
answer to its `exp`, and one without `exp` until the process ends or the cache starts over.

## Member types

| Type | Definition |
|---|---|
| [options](../bearer_auth-options.md) | the audience, the scopes, the leeway, the type's check, the realm, the cache |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](bearer_auth.md) | the middleware of a provider, of keys, or of introspection |
| [wrap](wrap.md) | the middleware around one handler |
| [close](close.md) | ends the middleware's work for every copy |

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net/oidc.h>
#include <sgcl/time.h>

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
    crypto::jose::jwk_set keys({key.public_key()});
    srv.use(net::oidc::bearer_auth(keys, "https://login.example", o));
    srv.route("/orders", [](net::http::request r, net::http::response_writer w) {
        w.write("orders of " + r.authenticated_user() + "\n");
    });
    for (const char* scope : {"orders:read profile", "profile"}) {
        auto req = net::http::test_request("GET", "/orders");
        req.set_bearer_token(token(scope));
        net::http::response_recorder rec;
        rec.serve(srv, req);
        print("{} {}", rec.status(),
              rec.status() == 200 ? rec.body() : rec.header("WWW-Authenticate") + "\n");
    }
}
```

Output:

```text
200 orders of ann
403 Bearer error="insufficient_scope", error_description="the token lacks a scope this resource needs", scope="orders:read"
```

## See also

- [access_token_of](../access_token_of.md)
- [provider](../provider/README.md)
- [oauth2::config](../../oauth2/config/README.md): introspection
- [http::basic_auth](../../http/basic_auth/README.md)
- RFC 6750, RFC 9068, RFC 7662
