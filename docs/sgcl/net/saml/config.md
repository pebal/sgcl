[sgcl](../../README.md) › [net](../README.md) › [saml](README.md)

# sgcl::net::saml::config

```cpp
#include <sgcl/net/saml.h>

namespace sgcl::net::saml {
    struct config {
        string entity_id;
        string acs_url;
        string slo_url;
        identity_provider idp;
        optional<net::tls::identity> identity;
        string name_id_format;
        bool force_authn = false;
        duration clock_skew = 3 * minute;
        bool want_assertions_signed = true;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::saml::config` is a [service_provider](service_provider/README.md)'s settings.

## Member objects

| Member | Description |
|---|---|
| `entity_id` | the SP's entity id, its name at the IdP (`https://app.example.com/saml`); the audience its assertions must name |
| `acs_url` | the Assertion Consumer Service: where the IdP posts its Responses |
| `slo_url` | the Single Logout Service: where the IdP sends logouts; empty: none |
| `idp` | the [identity_provider](identity_provider/README.md) |
| `identity` | the SP's certificate and key, a [tls::identity](../tls/identity/README.md) (an RSA or a P-256 key): its AuthnRequests and logouts signed (rsa-sha256, ecdsa-sha256), the certificate in its metadata; none: unsigned, none published. Copies of the config share the key; another kind of key is `invalid_argument` from the [service_provider](service_provider/README.md)'s constructor |
| `name_id_format` | the NameIDPolicy asked (`urn:oasis:names:tc:SAML:1.1:nameid-format:emailAddress`); empty: none asked |
| `force_authn` | the IdP asked to authenticate the user again, not from its own session |
| `clock_skew` | how far the IdP's clock may be from this one; 3 minutes by default |
| `want_assertions_signed` | the assertion itself must be signed (a signed Response around an unsigned assertion refused); `true` by default |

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
    println("{}", sp.settings().clock_skew.milliseconds() / 1000);
}
```

Output:

```text
180
```

## See also

- [service_provider](service_provider/README.md)
- [saml](README.md)
