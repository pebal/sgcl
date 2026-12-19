[sgcl](../../../README.md) › [net](../../README.md) › [saml](../README.md) › [service_provider](README.md)

# sgcl::net::saml::service_provider::login

```cpp
outgoing login(string_view relay_state = {}) const;
```

A sign-in: an AuthnRequest — its ID, IssueInstant, Destination, the ACS, the binding of the answer (HTTP-POST), ForceAuthn and NameIDPolicy as the settings say — by the IdP's HTTP-Redirect binding: deflated, base64, in the query with the RelayState, signed with the key of the SP's identity (rsa-sha256 or ecdsa-sha256 over the query) when it has one. By [login_post](login_post.md) when the IdP offers no redirect.

## Parameters

| Parameter | Description |
|---|---|
| `relay_state` | what comes back with the answer (where the user was going); at most 80 bytes by the profile |

## Return value

The [outgoing](../outgoing.md): the URL and the request's id.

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
    auto out = sp.login("/dashboard");
    bool relayed = out.url.as_string_view().find("&RelayState=%2Fdashboard") != std::string_view::npos;
    println("{} {}", relayed, out.request_id.as_string_view()[0]);
}
```

Output:

```text
true _
```

## See also

- [accept](accept.md), [login_post](login_post.md)
- [service_provider](README.md)
