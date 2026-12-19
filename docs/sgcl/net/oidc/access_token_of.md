[sgcl](../../README.md) › [net](../README.md) › [oidc](README.md)

# sgcl::net::oidc::access_token_of

```cpp
#include <sgcl/net/oidc/bearer_auth.h>   // or <sgcl/net/oidc.h>

namespace sgcl::net::oidc {
    optional<access_token> access_token_of(const http::request& r) noexcept;
}
```

The [access_token](access_token.md) a [bearer_auth](bearer_auth/README.md) let the request in by: its subject, its
client, its scopes, its claims, for a handler that decides by more than the scopes the middleware checked.

## Parameters

| Parameter | Description |
|---|---|
| `r` | a request a handler got |

## Return value

The token, a copy; `nullopt` for a request no bearer_auth let in.

## Complexity

Linear in the claims.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net/oidc.h>

using namespace sgcl;

int main() {
    auto req = net::http::test_request("GET", "/");
    println("{}", net::oidc::access_token_of(req).has_value());
}
```

Output:

```text
false
```

## See also

- [access_token](access_token.md)
- [bearer_auth](bearer_auth/README.md)
