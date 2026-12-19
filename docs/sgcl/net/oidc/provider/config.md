[sgcl](../../../README.md) › [net](../../README.md) › [oidc](../README.md) › [provider](README.md)

# sgcl::net::oidc::provider::config

```cpp
oauth2::config config(const string& client_id, string_view client_secret,    // (1)
                      const string& redirect_url,
                      const vector<string>& scopes = {}) const;
template<std::same_as<crypto::secret_text> S>
oauth2::config config(const string& client_id, const S& client_secret,       // (2)
                      const string& redirect_url,
                      const vector<string>& scopes = {}) const;
oauth2::config config(const config_fields& f) const;                         // (3)
```

An [oauth2::config](../../oauth2/config/README.md) of the provider's [endpoints](endpoints.md) for a client: its id, secret
and redirect, the scope `openid` first and the scopes given after it, the provider's HTTP client. That client is the
provider's, its pool shared: connections are reused between the provider and its configs, and the provider's
[close](close.md) ends it for a config handed out before (an exchange then ends with `io::errc::closed`), when the
provider made the client by [discover](discover.md) of an issuer alone; a client the program gave stays the program's.
Since the pool is shared, the config's holder ends the provider's client too by a
[close](../../http/client/close.md) of the config's `http`, and a
[token_source::close](../../oauth2/token_source/close.md) of a source the config made closes that pool's idle
connections, the provider's among them (a request of the provider then dials anew). The sign-in is then the
config's [authorization_url](../../oauth2/config/authorization_url.md) with the nonce of
[request_secrets](../request_secrets/README.md) and its [exchange](../../oauth2/config/exchange.md), whose token's
`id_token` [verify](verify.md) checks.

1. The client's id, secret, redirect and scopes given in that order. The secret is read where it lies — a literal, a
   `string`, a secret's `as_string_view()` — and copied into the config's
   [crypto::secret_text](../../../crypto/secret_text/README.md).
2. The same from a [crypto::secret_text](../../../crypto/secret_text/README.md), whose text is copied into the
   config's own; the source keeps its secret. It takes a `secret_text` alone: a literal, a `const char*` and a
   `string` go to (1).
3. The same named in a [config_fields](../provider-config_fields.md):
   `config({.client_id = …, .client_secret = …, .redirect_url = …, .scopes = {…}})`. The id and the secret are two
   opaque tokens of the provider that read alike; swapped, the exchange fails at the provider with `invalid_client`,
   and a secret given as the redirect would be sent to the user's browser.

## Parameters

| Parameter | Description |
|---|---|
| `client_id` | the client's id |
| `client_secret` | its secret, copied into the config; `""` for a public client |
| `redirect_url` | where the provider sends the user back |
| `scopes` | more scopes: `email`, `profile` |
| `f` | the four by name, as above |

## Return value

The config.

## Complexity

Linear in the number of scopes.

## Exceptions

None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/crypto.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net/oauth2.h>
#include <sgcl/net/oidc.h>
#include <sgcl/net.h>
#include <sgcl/time.h>

using namespace sgcl;

int main() {
    auto key = crypto::jose::jwk::generate(crypto::jose::algorithm::es256, {.kid = "k1"});
    string keys = crypto::jose::jwk_set{key.public_key()}.to_json();
    net::listener l = net::tcp::listen("127.0.0.1:0");
    string issuer = "http://127.0.0.1:" + to_string(l.local_endpoint().port());
    net::http::server op;  // the provider, here in the program
    op.route("GET /.well-known/openid-configuration",
             [issuer](net::http::request, net::http::response_writer w) {
                 w.write(R"({"issuer":")" + issuer + R"(","jwks_uri":")" + issuer + R"(/keys",)"
                         R"("userinfo_endpoint":")" + issuer + R"(/userinfo",)"
                         R"("token_endpoint":")" + issuer + R"(/token"})");
             });
    op.route("GET /keys", [keys](net::http::request, net::http::response_writer w) {
        w.write(keys);
    });
    op.route("GET /userinfo", [](net::http::request, net::http::response_writer w) {
        w.write(R"({"sub":"ann","name":"Ann Example"})");
    });
    auto serving = async::spawn(op.async_serve(l));
    auto provider = net::oidc::provider::discover(issuer);
    net::oauth2::config cfg = provider->config({.client_id = "web",
                                                .client_secret = "s3cret",
                                                .redirect_url = "http://127.0.0.1:8080/callback",
                                                .scopes = {"email"}});
    println("{} {} {}", cfg.scopes[0], cfg.scopes[1], cfg.endpoints.token == issuer + "/token");
    op.close();
}
```

Output:

```text
openid email true
```

The same config with the four given in order (1):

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
    net::oauth2::config cfg =
        provider->config("web", "s3cret", "http://127.0.0.1:8080/callback", {"email"});
    println("{} {} {}", cfg.client_id, cfg.redirect_url, cfg.scopes.size());
    op.close();
}
```

Output:

```text
web http://127.0.0.1:8080/callback 2
```

## See also

- [config_fields](../provider-config_fields.md)
- [endpoints](endpoints.md)
- [request_secrets](../request_secrets/README.md)
- [provider](README.md)
