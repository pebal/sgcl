[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [request](README.md)

# sgcl::net::http::request::basic_auth

```cpp
optional<credentials> basic_auth() const noexcept;
```

The user and the password of the request's `Authorization: Basic`, Go's `r.BasicAuth`: what a handler of its own reads
when it does not go through [basic_auth](../basic_auth/README.md). The value read is the request's secret, the one
[set_authorization](set_authorization.md) or [set_basic_auth](set_basic_auth.md) gave, else the `Authorization` field,
a received request's. The scheme without case, the user before the first colon of the decoded text, the password after
it. The base64 is decoded into a buffer zeroed as the call returns, and the password lands in the
[crypto::secret_text](../../../crypto/secret_text/README.md) of the result; a received request's field is the
request's, a header as any other.

## Parameters

None.

## Return value

The user and the password as [credentials](../credentials.md); `nullopt` for no `Authorization`, another scheme, or a value that is not base64 of a
text with a colon.

## Complexity

Linear in the value.

## Exceptions

None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::http::server srv;
    srv.route("GET /", [](net::http::request req, net::http::response_writer w) {
        if (auto who = req.basic_auth()) {
            w.write(who->user + " / " + who->password.as_string_view() + "\n");
        }
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    string url = "http://127.0.0.1:" + to_string(l.local_endpoint().port()) + "/";

    net::http::request req("GET", url);
    req.set_basic_auth("Aladdin", "open sesame");
    net::http::client web;
    print("{}", web.send(req)->text().value());
    println("{}", net::http::test_request("GET", "/").basic_auth().has_value());
    srv.close();
}
```

Output:

```text
Aladdin / open sesame
false
```

## See also

- [set_basic_auth](set_basic_auth.md)
- [authorization](authorization.md): the secret the request carries
- [authenticated_user](authenticated_user.md)
- [request](README.md)
