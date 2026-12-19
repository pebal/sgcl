[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [request](README.md)

# sgcl::net::http::request::set_credentials

```cpp
request& set_credentials(const string& user, string_view password) noexcept;    // (1)
template<std::same_as<crypto::secret_text> S>
request& set_credentials(const string& user, const S& password) noexcept;       // (2)
```

Gives the request credentials to answer a 401 of its origin with: once, Digest when the server offers it (the strongest
algorithm of SHA-512/256, SHA-256 and MD5), else Basic, the protection space then remembered by the client for the next
requests (see [client](../client/README.md)). They win over the client's [credentials](../credentials.md). Nothing is
sent before the server asks, nor to another origin a redirect leads to. A body is sent again for the answer, so a request
with a stream body gets the 401.

The password is copied into the request's own [crypto::secret_text](../../../crypto/secret_text/README.md), so the text
it was read from may change or go after the call; the copy is zeroed when the request's state is collected. (1) reads
it from a view, which a literal, a `const char*` and a `string` give; (2) takes a `secret_text` as itself, a template
that only a `secret_text` deduces, so that a literal is never ambiguous between the two.

## Parameters

| Parameter | Description |
|---|---|
| `user` | the user |
| `password` | the password, a view (1) or a `secret_text` (2), copied |

## Return value

`*this`.

## Complexity

Linear in the length of the password.

## Exceptions

None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/crypto.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::http::server srv;
    srv.use(net::http::digest_auth("files", [](const string& u) -> optional<crypto::secret_text> {
        if (u == "ann") {
            return crypto::secret_text("secret");
        }
        return nullopt;
    }));
    srv.route("GET /me", [](net::http::request req, net::http::response_writer w) {
        w.write(req.authenticated_user());
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    string url = "http://127.0.0.1:" + to_string(l.local_endpoint().port()) + "/me";
    crypto::secret_text password = "secret";
    net::http::request req("GET", url);
    req.set_credentials("ann", password);
    net::http::client web;
    println("{}", web.send(req)->text().value());
    srv.close();
}
```

Output:

```text
ann
```

## See also

- [credentials](../credentials.md)
- [set_basic_auth](set_basic_auth.md)
- [request](README.md)
