[sgcl](../../../README.md) › [net](../../README.md) › [oauth2](../README.md)

# sgcl::net::oauth2::token

```cpp
#include <sgcl/net/oauth2/oauth2.h>   // or <sgcl/net/oauth2.h>

namespace sgcl::net::oauth2 {
    struct token;
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

A token of the token endpoint (RFC 6749 §5.1): the access token and its type, the refresh token, the scope the server
granted, OpenID Connect's ID token, when it expires and the response without its two secrets. A value: what the server
said when it was asked, never changed behind the program's back; a [token_source](../token_source/README.md) is what
keeps a current one. Go's `oauth2.Token`.

The access and refresh tokens are [crypto::secret_text](../../../crypto/secret_text/README.md): a literal sets them,
in an assignment or a designated initializer (`t.access_token = "…"`), a `string` only by name,
`crypto::secret_text(s)`. They are read where they are used, through `as_string_view()`: a program that prints one
writes `t.access_token.as_string_view()`, since `{}` of a secret prints `[REDACTED]`. They come out of the server's
answer straight into their secrets: the answer is read as a secret and the two members are cut out of it before the
rest is parsed into `raw`. A token source that refreshes zeroes the token it kept at once.

## Rules

- `expiry` is the moment the token came plus its `expires_in`; a token without one never expires to the client.
- A copy is another value with the same strings; it copies the two secrets with itself, each copy in storage of its
  own zeroed when it goes.

## Member objects

| Member | Description |
|---|---|
| `access_token` | what a request to the resource carries, a `crypto::secret_text` |
| `token_type` | `Bearer` by default; the server's when it sends one |
| `refresh_token` | what [refresh](../config/refresh.md) trades for a new token, a `crypto::secret_text`; empty when the server gave none |
| `scope` | the scopes granted, separated by spaces; `""` when the server did not say (those asked for) |
| `id_token` | OpenID Connect's ID token, a JWT; `""` without OpenID |
| `expiry` | `optional<time::datetime>`: when it expires; nullopt when the server did not say |
| `raw` | `encoding::json`: the response without its two secrets (`access_token`, `refresh_token`), for the server's own members |

## Member functions

| Function | Description |
|---|---|
| [valid](valid.md) | whether the access token is there and 10 seconds from its expiry |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net/oauth2.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::http::server as;  // the authorization server, here in the program
    as.route("POST /token", [](net::http::request req, net::http::response_writer w) {
        w.write(R"({"access_token":"at-1","token_type":"bearer",)"
                R"("expires_in":3600,"refresh_token":"rt-1","scope":"read","tenant":"eu"})");
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(as.async_serve(l));
    string base = "http://127.0.0.1:" + to_string(l.local_endpoint().port());
    net::oauth2::config cfg;
    cfg.endpoints.token = base + "/token";
    net::oauth2::token t = cfg.client_credentials().value();
    println("{} {} {} {}", t.access_token.as_string_view(), t.token_type,
            t.refresh_token.as_string_view(), t.scope);
    println("{} {}", t.valid(), t.raw["tenant"].as_string());
    as.close();
}
```

Output:

```text
at-1 bearer rt-1 read
true eu
```

## See also

- [token_source](../token_source/README.md)
- [config](../config/README.md)
