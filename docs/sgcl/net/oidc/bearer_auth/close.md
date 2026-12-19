[sgcl](../../../README.md) › [net](../../README.md) › [oidc](../README.md) › [bearer_auth](README.md)

# sgcl::net::oidc::bearer_auth::close

```cpp
void close() const noexcept;
```

Ends the middleware's work, for this handle and every copy. It zeroes three things: the introspection config's client
secret, its copy of that config's HTTP [credentials](../../http/credentials.md), and the key of the introspection
cache. The cache is emptied. Each is zeroed at once, or by the request using it on another thread as that request
ends.

Every request after it is refused as a token that fails the check: 401 with `error="invalid_token"`. A closed
middleware fails closed, letting nobody in. A request being checked when it is called finishes its check.

The [provider](../provider/README.md) and the introspection config's HTTP client are the program's, the config's
default client too. The provider is not touched, and the client's idle connections are closed. An introspection in
flight through that client ends with its request, and the program closes the client itself. A second call does
nothing more.

## Parameters

None.

## Return value

None.

## Complexity

Linear in the cached answers and in the idle connections of the introspection's HTTP client.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net/oauth2.h>
#include <sgcl/net/oidc.h>

using namespace sgcl;

int main() {
    net::oauth2::config c;
    c.client_id = "api";
    c.client_secret = "s3cret";
    c.endpoints.introspection = "http://127.0.0.1:1/introspect";
    net::oidc::bearer_auth auth(c, {});
    net::http::server srv;
    srv.use(auth);
    srv.route("/orders", [](net::http::request, net::http::response_writer w) {
        w.write("orders\n");
    });
    auth.close();  // the secret zeroed: every request refused from now on
    auto req = net::http::test_request("GET", "/orders");
    req.set_bearer_token("an-opaque-token");
    net::http::response_recorder rec;
    rec.serve(srv, req);
    println("{} {}", rec.status(), rec.header("WWW-Authenticate"));
}
```

Output:

```text
401 Bearer error="invalid_token", error_description="the middleware is closed"
```

## See also

- [sgcl::net::oidc::bearer_auth](README.md)
