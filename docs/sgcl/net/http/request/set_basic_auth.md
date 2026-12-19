[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [request](README.md)

# sgcl::net::http::request::set_basic_auth

```cpp
request& set_basic_auth(string_view user, string_view password) noexcept;
```

Sets the request's `Authorization` to `Basic` and the base64 of `user:password` (RFC 7617), sent with the request
whatever the server asks, Go's `SetBasicAuth`: [set_authorization](set_authorization.md) of that value, the request's
secret, not a field. [header](header.md) does not show it; [authorization](authorization.md) and
[basic_auth](basic_auth.md) read it. The password is in clear text: over https alone. The value follows a redirect to
the same host or one under it and is dropped on the way to another, as every `Authorization` is; a client's
[credentials](../credentials.md) are sent only when a server asks.

The user and the password are read here and not kept, each a [string_view](../../../core/aliases.md), which every
text converts to: a [crypto::secret_text](../../../crypto/secret_text/README.md) is passed as `s.as_string_view()`.
`user:password` is gathered in a buffer zeroed as the call returns, and the value is written in wiping storage of its
exact size, then goes and is zeroed as [set_authorization](set_authorization.md#how-it-works) says.

## Parameters

| Parameter | Description |
|---|---|
| `user` | the user, without a colon (RFC 7617 §2: the first colon parts the two), read during the call |
| `password` | the password, read during the call |

## Return value

`*this`.

## Complexity

Linear in the lengths.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/http.h>

using namespace sgcl;

int main() {
    net::http::request req("GET", "https://api.example/v1/status");
    req.set_basic_auth("Aladdin", "open sesame");
    println("{}", req.authorization().as_string_view());
    println("[{}]", req.header("Authorization"));
}
```

Output:

```text
Basic QWxhZGRpbjpvcGVuIHNlc2FtZQ==
[]
```

## See also

- [basic_auth](basic_auth.md): the user and the password read back
- [set_authorization](set_authorization.md): the whole value
- [set_credentials](set_credentials.md): sent only when asked
- [request](README.md)
