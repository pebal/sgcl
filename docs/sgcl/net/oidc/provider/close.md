[sgcl](../../../README.md) › [net](../../README.md) › [oidc](../README.md) › [provider](README.md)

# sgcl::net::oidc::provider::close

```cpp
void close() const noexcept;
```

Ends the provider's work, for this handle and every copy:

- its key set is dropped, and no key set is fetched after it;
- its copy of the HTTP client's [credentials](../../http/credentials.md) is zeroed, and the protection spaces the
  client's pool kept for them after a 401 are dropped;
- an HTTP client the provider made, by [discover](discover.md) of an issuer alone, is closed whole by
  [http::client::close](../../http/client/close.md), and a fetch in flight ends with `io::errc::closed`;
- an HTTP client the program gave stays the program's: its idle connections are closed and it stays usable. A fetch
  in flight through it ends with its request, and the program closes that client itself. The key set such a fetch
  brings after the close is dropped and not kept.

After it, [verify](verify.md) and [userinfo](userinfo.md) answer an `oauth2::error` whose `transport()` is
`io::errc::closed`. A [bearer_auth](../bearer_auth/README.md) made over the provider looks at the provider's close
before its keys, so it refuses every token from then on with 401 `invalid_token`, "the provider is closed". A
[config](config.md) handed out before shares the provider's HTTP client: one the provider made is closed for the
config too, whose exchanges then end with `io::errc::closed`, and one the program gave stays the program's. A second
call does nothing more.

## Parameters

None.

## Return value

None.

## Complexity

Linear in the connections of the HTTP client's pool and in its protection spaces.

## Exceptions

None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net/oidc.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::listener l = net::tcp::listen("127.0.0.1:0");
    string issuer = "http://127.0.0.1:" + to_string(l.local_endpoint().port());
    net::http::server srv;
    srv.route("GET /.well-known/openid-configuration", [issuer](net::http::request,
                                                                net::http::response_writer w) {
        w.write(R"({"issuer":")" + issuer + R"(","jwks_uri":")" + issuer + R"(/keys"})");
    });
    auto serving = async::spawn(srv.async_serve(l));

    auto found = net::oidc::provider::discover(issuer);
    found->close();  // the provider's own HTTP client closed with it
    auto checked = found->verify("a.b.c", {.client_id = "web"});
    println("{}", checked.error().transport()->code() == io::errc::closed);
    srv.close();
}
```

Output:

```text
true
```

## See also

- [discover](discover.md)
- [http::client::close](../../http/client/close.md)
- [sgcl::net::oidc::provider](README.md)
