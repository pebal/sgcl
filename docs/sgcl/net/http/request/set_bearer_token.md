[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [request](README.md)

# sgcl::net::http::request::set_bearer_token

```cpp
request& set_bearer_token(string_view token) noexcept;    // (1)
template<std::same_as<crypto::secret_text> S>
request& set_bearer_token(const S& token) noexcept;       // (2)
```

Sets the request's `Authorization` to `Bearer` and the token (RFC 6750 §2.1): [set_authorization](set_authorization.md)
of that value, written straight into the request's [crypto::secret_text](../../../crypto/secret_text/README.md), with
no text of it on the way, where a program building `"Bearer " + token` itself would make a plain string of the token.
The value is the request's secret, not a field: [header](header.md) does not show it,
[authorization](authorization.md) does. An empty token takes the `Authorization` away. Go has no such call: a program
sets the header.

1. Reads the token from a view, which a literal, a `const char*` and a `string` give.
2. Takes a `secret_text` as itself, copied the same way: a template that only a `secret_text` deduces, so that a
   literal is never ambiguous between the two.

The value goes, follows a redirect and is zeroed as [set_authorization](set_authorization.md#how-it-works) says.

## Parameters

| Parameter | Description |
|---|---|
| `token` | the token alone, without the scheme; a view (1) or a `secret_text` (2), copied; empty: none |

## Return value

`*this`.

## Complexity

Linear in the length of the token.

## Exceptions

None. A token with CR, LF, NUL or another control but a tab is refused by the send, as
[set_authorization](set_authorization.md) says.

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
    srv.route("GET /me", [](net::http::request req, net::http::response_writer w) {
        w.write(req.header("Authorization") == "Bearer s3cr3t-t0ken" ? "token seen\n" : "no token\n");
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    string url = "http://127.0.0.1:" + to_string(l.local_endpoint().port()) + "/me";

    crypto::secret_text token = "s3cr3t-t0ken";  // read from a vault or a file
    net::http::request req("GET", url);
    req.set_bearer_token(token);
    println("{}", req.header("Authorization").empty());
    println("{}", req.authorization().equals("Bearer s3cr3t-t0ken"));
    net::http::client web;
    print("{}", web.send(req)->text().value());
    srv.close();
}
```

Output:

```text
true
true
token seen
```

## See also

- [set_authorization](set_authorization.md): the whole value
- [authorization](authorization.md): the value read back
- [request](README.md)
