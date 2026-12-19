[sgcl](../../../README.md) › [net](../../README.md) › [saml](../README.md) › [service_provider](README.md)

# sgcl::net::saml::service_provider::logout

```cpp
outgoing logout(string_view name_id, string_view session_index, string_view relay_state = {}) const;
```

A logout of the user's session at the IdP: a LogoutRequest of the NameID and the SessionIndex the [assertion](../assertion/README.md) gave, by the IdP's HTTP-Redirect binding, signed with the SP's key when it has one; the IdP answers at the SLO with a LogoutResponse ([accept_logout_response](accept_logout_response.md)).

An IdP that offers its SingleLogoutService by HTTP-POST alone (`slo_post_url` without `slo_redirect_url`) reads no
message of the Redirect binding, so to it the request goes by HTTP-POST, as [login_post](login_post.md)'s does: the
request enveloped-signed with the SP's key when it has one, in `form_html`, the page the program answers the browser
with (status 200, `text/html`), whose form posts itself to `url`, the IdP's endpoint, which then carries no message.

## Parameters

| Parameter | Description |
|---|---|
| `name_id` | the user's NameID |
| `session_index` | the session |
| `relay_state` | what comes back with the answer |

## Return value

The [outgoing](../outgoing.md): by HTTP-Redirect the URL with the message and an empty `form_html`; to an IdP of
HTTP-POST alone the form and its action; the request's id in both.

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
    c.idp.slo_post_url = "https://idp.example.com/slo-post";
    // an IdP whose logout endpoint is of HTTP-POST alone
    auto posted = net::saml::service_provider(c).logout("alice@example.com", "_s1");
    println("{} {}", posted.url, posted.form_html.empty());
    c.idp.slo_redirect_url = "https://idp.example.com/slo";
    auto redirected = net::saml::service_provider(c).logout("alice@example.com", "_s1");
    bool in_url = redirected.url.as_string_view().starts_with("https://idp.example.com/slo?");
    println("{} {}", in_url, redirected.form_html.empty());
}
```

Output:

```text
https://idp.example.com/slo-post false
true true
```

## See also

- [accept_logout_response](accept_logout_response.md)
- [service_provider](README.md)
