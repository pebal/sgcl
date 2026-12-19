[sgcl](../../../README.md) › [net](../../README.md) › [saml](../README.md) › [service_provider](README.md)

# sgcl::net::saml::service_provider::metadata

```cpp
string metadata() const;
```

The SP's metadata (SAML Metadata §2.4.4), what the IdP's administrator imports: an EntityDescriptor of its entity id with an SPSSODescriptor — AuthnRequestsSigned when it has a key, WantAssertionsSigned, its certificate, its SLO (HTTP-Redirect), the NameID format, its ACS (HTTP-POST).

## Parameters

None.

## Return value

The XML.

## Complexity

Linear in the settings.

## Exceptions

None.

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
    string md = sp.metadata();
    println("{}", md.as_string_view().find("AssertionConsumerService") != std::string_view::npos);
}
```

Output:

```text
true
```

## See also

- [identity_provider::parse](../identity_provider/parse.md)
- [service_provider](README.md)
