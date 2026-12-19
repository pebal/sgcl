[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [basic_auth](README.md)

# sgcl::net::http::basic_auth::basic_auth

```cpp
basic_auth(const string& realm, function<bool(const string& user, string_view password)> verify);
```

The middleware of a realm, the name a browser shows when it asks for the password, and of the function that says whether
a user and a password are right. The user and the password are what the client sent, the user before the first colon and
the password after it (RFC 7617 §2), as UTF-8. The password is a view of the decoded bytes, held by the server in a
[crypto::secret_text](../../../crypto/secret_text/README.md) for the time of the call and zeroed as it answers; a
function that keeps it past the call writes `crypto::secret_text(password)`. A function written `(const string& user,
const string& password)` does not compile, since a `string` is made of a view only explicitly; it would make a managed
copy of the password on every call, which nobody zeroes: the `string_view` form is the one to write.

## Parameters

| Parameter | Description |
|---|---|
| `realm` | the protection space's name, in the challenge |
| `verify` | `true` for a user and a password let in; the password a view that lives for the call |

## Complexity

Constant.

## Exceptions

What the move of `verify` throws.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/http.h>

using namespace sgcl;

int main() {
    net::http::basic_auth guard("reports", [](const string& user, string_view password) {
        return user == "auditor" && password == "2026";
    });
    net::http::server srv;
    srv.use(guard);
    srv.route("GET /", [](net::http::request req, net::http::response_writer w) {
        w.write(req.authenticated_user());
    });
    auto req = net::http::test_request("GET", "/");
    req.set_basic_auth("auditor", "2026");
    net::http::response_recorder rec;
    rec.serve(srv, req);
    println("{}", rec.body());
}
```

Output:

```text
auditor
```

## See also

- [basic_auth](README.md)
