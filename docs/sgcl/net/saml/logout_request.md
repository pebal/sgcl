[sgcl](../../README.md) › [net](../README.md) › [saml](README.md)

# sgcl::net::saml::logout_request

```cpp
#include <sgcl/net/saml.h>

namespace sgcl::net::saml {
    struct logout_request {
        string id;
        string name_id;
        vector<string> session_indexes;
        string response_url;
        string form_html;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::saml::logout_request` is a LogoutRequest of the IdP's, verified by
[accept_logout](service_provider/accept_logout.md): whose sessions to end, and the LogoutResponse to send the
browser back with once they are ended.

## Member objects

| Member | Description |
|---|---|
| `id` | the request's ID |
| `name_id` | the user's NameID |
| `session_indexes` | the sessions to end; empty: every session of the user |
| `response_url` | the LogoutResponse by HTTP-Redirect, to redirect to; by HTTP-POST, where the form posts |
| `form_html` | the LogoutResponse by HTTP-POST, when the IdP takes only that |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/saml.h>

using namespace sgcl;

int main() {
    net::saml::logout_request r;
    r.name_id = "alice@example.com";
    println("{} {}", r.name_id, r.session_indexes.size());
}
```

Output:

```text
alice@example.com 0
```

## See also

- [service_provider::accept_logout](service_provider/accept_logout.md)
- [saml](README.md)
