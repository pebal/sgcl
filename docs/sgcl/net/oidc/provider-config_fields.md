[sgcl](../../README.md) › [net](../README.md) › [oidc](README.md) › [provider](provider/README.md) › config_fields

# sgcl::net::oidc::provider::config_fields

```cpp
#include <sgcl/net/oidc/oidc.h>   // or <sgcl/net/oidc.h>

namespace sgcl::net::oidc {
    class provider {
    public:
        struct config_fields {
            string client_id;
            crypto::secret_text client_secret;
            string redirect_url;
            vector<string> scopes;
        };
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::oidc::provider::config_fields` is the client's part of a [config](provider/config.md), by name:
`provider.config({.client_id = …, .client_secret = …, .redirect_url = …, .scopes = {…}})`. A plain struct, its
fields in the order of the positional `config(client_id, client_secret, redirect_url, scopes)`. The id and the secret
are two opaque tokens the provider issued, which read alike without their names; swapped, nothing fails until the
provider refuses the exchange, and a secret given where the redirect stands would travel in the user's browser. Go's
`oauth2.Config` is a struct set by name the same way.

The secret is a [crypto::secret_text](../../crypto/secret_text/README.md): a literal sets it, in an assignment or a
designated initializer (`{.client_secret = "…"}`), a `string` only by name, `crypto::secret_text(s)`. The struct
copies it with itself, each copy in storage of its own zeroed when it goes; [config](provider/config.md) reads it
through `as_string_view()` into the config's own.

## Member objects

| Member | Description |
|---|---|
| `client_id` | the client's id, as the provider registered it |
| `client_secret` | its secret, a `crypto::secret_text`; empty by default: a public client |
| `redirect_url` | where the provider sends the user back; empty by default |
| `scopes` | more scopes after `openid`, which comes first always: `email`, `profile`; empty by default |

## Example

The fields set one after another, the config made from them:

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net/oauth2.h>
#include <sgcl/net/oidc.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::listener l = net::tcp::listen("127.0.0.1:0");
    string issuer = "http://127.0.0.1:" + to_string(l.local_endpoint().port());
    net::http::server op;  // the provider, here in the program
    op.route("GET /.well-known/openid-configuration",
             [issuer](net::http::request, net::http::response_writer w) {
                 w.write(R"({"issuer":")" + issuer + R"(","jwks_uri":")" + issuer + R"(/keys"})");
             });
    auto serving = async::spawn(op.async_serve(l));
    auto provider = net::oidc::provider::discover(issuer);

    net::oidc::provider::config_fields client;
    client.client_id = "spa";
    client.redirect_url = "http://127.0.0.1:8080/callback";
    client.scopes = {"profile", "email"};
    net::oauth2::config cfg = provider->config(client);
    println("{} | {} | {}", cfg.client_id, cfg.client_secret.empty(), cfg.scopes.size());
    op.close();
}
```

Output:

```text
spa | true | 3
```

## See also

- [config](provider/config.md): what takes the fields
- [oauth2::config](../oauth2/config/README.md): what it makes
- [provider](provider/README.md)
