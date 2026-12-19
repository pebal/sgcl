[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [request](README.md)

# sgcl::net::http::request::authorization

```cpp
const crypto::secret_text& authorization() const noexcept;
```

Returns the `Authorization` the request carries as a secret: the value [set_authorization](set_authorization.md),
[set_bearer_token](set_bearer_token.md) or [set_basic_auth](set_basic_auth.md) gave, a
[crypto::secret_text](../../../crypto/secret_text/README.md), read where it is used through `as_string_view()` or
compared by `equals`; empty when the request has none. A received request's `Authorization` is a field of its head,
read by [header](header.md) or [basic_auth](basic_auth.md): its `authorization()` is empty.

## Parameters

None.

## Return value

A reference to the request's secret, valid while the request lives and until the next call of
[set_authorization](set_authorization.md), [set_bearer_token](set_bearer_token.md) or
[set_basic_auth](set_basic_auth.md).

## Complexity

Constant.

## Exceptions

None.

## Notes

A request the program builds in its own process and hands to a handler ([test_request](../test_request.md)) may carry
the secret: the [basic_auth](../basic_auth/README.md) and [digest_auth](../digest_auth/README.md) middlewares,
[oidc::bearer_auth](../../oidc/bearer_auth/README.md), the scope of [idempotency](../idempotency/README.md) and
[basic_auth](basic_auth.md) read it first, then the field. A handler of the program's own that reads
`header("Authorization")` sees only a field.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::http::server srv;
    srv.route("GET /me", [](net::http::request req, net::http::response_writer w) {
        w.write(to_string(req.authorization().empty()) + " " + req.header("Authorization") + "\n");
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    string url = "http://127.0.0.1:" + to_string(l.local_endpoint().port()) + "/me";

    net::http::request req("GET", url);
    req.set_bearer_token("t0k");
    println("{}", req.authorization().equals("Bearer t0k"));
    net::http::client web;
    print("{}", web.send(req)->text().value());
    req.set_authorization("");
    println("{}", req.authorization().empty());
    srv.close();
}
```

Output:

```text
true
true Bearer t0k
true
```

## See also

- [set_authorization](set_authorization.md), [set_bearer_token](set_bearer_token.md), [set_basic_auth](set_basic_auth.md)
- [header](header.md): a field
- [request](README.md)
