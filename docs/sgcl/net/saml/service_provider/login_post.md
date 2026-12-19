[sgcl](../../../README.md) › [net](../../README.md) › [saml](../README.md) › [service_provider](README.md)

# sgcl::net::saml::service_provider::login_post

```cpp
outgoing login_post(string_view relay_state = {}) const;
```

A sign-in by HTTP-POST: the page whose form posts the AuthnRequest (base64, enveloped-signed with the SP's key when it has one) to the IdP's SingleSignOnService of that binding.

## Parameters

| Parameter | Description |
|---|---|
| `relay_state` | what comes back with the answer |

## Return value

The [outgoing](../outgoing.md): the page, the URL it posts to, the request's id.

## Complexity

Linear in the request.

## Exceptions

`std::logic_error` when the config's identity is [closed](../../tls/identity/close.md): the request would go
unsigned.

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
    auto out = sp.login_post();
    println("{}", out.form_html.as_string_view().find("name=\"SAMLRequest\"") != std::string_view::npos);
}
```

Output:

```text
true
```

## See also

- [login](login.md)
- [service_provider](README.md)
