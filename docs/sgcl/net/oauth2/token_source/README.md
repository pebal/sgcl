[sgcl](../../../README.md) › [net](../../README.md) › [oauth2](../README.md)

# sgcl::net::oauth2::token_source

```cpp
#include <sgcl/net/oauth2/oauth2.h>   // or <sgcl/net/oauth2.h>

namespace sgcl::net::oauth2 {
    class token_source;
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

Valid tokens of a [config](../config/README.md), Go's `oauth2.TokenSource` with its `ReuseTokenSource`: the current
token while it is [valid](../token/valid.md), a new one when it is not — of its refresh token, or of the client's
credentials. However many tasks ask at once, one refresh runs and the others wait for it and take its token. Its
[client](client.md) is an [http::client](../../http/client/README.md) that sends the token with every request.

## Rules

- Made by [config::source](../config/source.md).
- A handle of one word: copies share the token, and any number of tasks and threads may use one.
- A refresh token the server rotates is kept: the next refresh uses the new one.
- Its state keeps the config, with its [secret](../../../crypto/secret_text/README.md), and the token until
  [close](close.md), which zeroes them at once, or by the refresh using them on another thread as it ends; a source
  never closed keeps them until the collector destroys its state. A refresh replaces the token, the old one zeroed at
  once.
- The config's HTTP client is the program's, its default one too: [close](close.md) closes its idle connections and
  no more. The program closes that client itself, or its connections in use end with their requests.

## Member functions

| Function | Description |
|---|---|
| [token](token.md) | the token now, refreshed when it expired |
| [refresh, async_refresh](refresh.md) | the token refreshed now |
| [client](client.md) | an http::client that sends the tokens |
| [close](close.md) | ends the source's work for every copy |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net/oauth2.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::http::server srv;  // the authorization server and the resource, here in the program
    srv.route("POST /token", [](net::http::request req, net::http::response_writer w) {
        w.write(R"({"access_token":"at-1","expires_in":3600})");
    });
    srv.route("GET /api/me", [](net::http::request req, net::http::response_writer w) {
        w.write("you sent " + req.header("Authorization"));
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    string base = "http://127.0.0.1:" + to_string(l.local_endpoint().port());

    net::oauth2::config cfg;
    cfg.endpoints.token = base + "/token";
    net::http::client api = cfg.source().client();
    println("{}", api.get(base + "/api/me")->text().value());
    srv.close();
}
```

Output:

```text
you sent Bearer at-1
```

## See also

- [config::source](../config/source.md)
- [token](../token/README.md)
