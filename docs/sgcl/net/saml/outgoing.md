[sgcl](../../README.md) › [net](../README.md) › [saml](README.md)

# sgcl::net::saml::outgoing

```cpp
#include <sgcl/net/saml.h>

namespace sgcl::net::saml {
    struct outgoing {
        string url;
        string form_html;
        string request_id;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::saml::outgoing` is a message a [service_provider](service_provider/README.md) sends through the
browser: by HTTP-Redirect, the URL to answer with a 302; by HTTP-POST, the page whose form posts itself (its `url`
the form's action); and the id of the request, which the program keeps in the user's session until the answer
comes.

## Member objects

| Member | Description |
|---|---|
| `url` | HTTP-Redirect: the URL to redirect to; HTTP-POST: where the form posts |
| `form_html` | HTTP-POST: the page to answer with; empty for a redirect |
| `request_id` | the request's ID, for [accept](service_provider/accept.md)'s `request_ids` |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/saml.h>

using namespace sgcl;

int main() {
    net::saml::config c;
    c.entity_id = "https://app.example.com/saml";
    c.acs_url = "https://app.example.com/saml/acs";
    c.slo_url = "https://app.example.com/saml/slo";
    c.idp.entity_id = "https://idp.example.com";
    c.idp.sso_redirect_url = "https://idp.example.com/sso";
    net::saml::service_provider sp(c);
    auto out = sp.login("/dashboard");
    bool redirect = out.url.as_string_view().starts_with("https://idp.example.com/sso?SAMLRequest=");
    println("{} {}", redirect, out.form_html.empty());
}
```

Output:

```text
true true
```

## See also

- [service_provider::login](service_provider/login.md)
- [saml](README.md)
