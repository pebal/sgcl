[sgcl](../../../README.md) › [net](../../README.md) › [saml](../README.md) › [identity_provider](README.md)

# sgcl::net::saml::identity_provider::parse

```cpp
static expected<identity_provider, io::error> parse(string_view metadata_xml);
```

An IdP of its metadata: an EntityDescriptor, or the first of an EntitiesDescriptor (a federation's) that has an IDPSSODescriptor; its SingleSignOnService and SingleLogoutService by binding, its signing certificates.

## Parameters

| Parameter | Description |
|---|---|
| `metadata_xml` | the metadata |

## Return value

The IdP; `net::errc::malformed_saml` for XML that is no IdP's metadata, or has no entity id, no SingleSignOnService or no signing certificate.

## Complexity

Linear in the metadata.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <sgcl/net/saml.h>
#include <sgcl/time.h>

using namespace sgcl;

int main() {
    auto key = crypto::p256::private_key::generate();
    auto cert = crypto::x509::create_certificate({.common_name = "idp.example.com"}, key).value();
    string md = string::concat(
        "<md:EntityDescriptor xmlns:md=\"urn:oasis:names:tc:SAML:2.0:metadata\"",
        " entityID=\"https://idp.example.com\">",
        "<md:IDPSSODescriptor protocolSupportEnumeration=\"urn:oasis:names:tc:SAML:2.0:protocol\">",
        "<md:KeyDescriptor use=\"signing\">",
        "<ds:KeyInfo xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\">",
        "<ds:X509Data><ds:X509Certificate>", encoding::base64::standard.encode(cert.raw()),
        "</ds:X509Certificate>",
        "</ds:X509Data></ds:KeyInfo></md:KeyDescriptor><md:SingleSignOnService",
        " Binding=\"urn:oasis:names:tc:SAML:2.0:bindings:HTTP-Redirect\"",
        " Location=\"https://idp.example.com/sso\"/>",
        "</md:IDPSSODescriptor></md:EntityDescriptor>");
    auto idp = net::saml::identity_provider::parse(md).value();
    println("{} {} {}", idp.entity_id, idp.sso_redirect_url, idp.signing.size());
}
```

Output:

```text
https://idp.example.com https://idp.example.com/sso 1
```

## See also

- [fetch](fetch.md)
- [identity_provider](README.md)
