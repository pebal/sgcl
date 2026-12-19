[sgcl](../../../README.md) › [net](../../README.md) › [saml](../README.md) › [assertion](README.md)

# sgcl::net::saml::assertion::attribute

```cpp
vector<string> attribute(string_view name) const;
```

The values of an attribute by its Name, or its FriendlyName.

## Parameters

| Parameter | Description |
|---|---|
| `name` | the attribute's Name (`urn:oid:0.9.2342.19200300.100.1.3`) or FriendlyName (`mail`) |

## Return value

Its values in order; empty when there is none.

## Complexity

Linear in the attributes.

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
    auto idp_key = crypto::p256::private_key::generate();
    auto idp_cert = crypto::x509::create_certificate({.common_name = "idp.example.com"},
                                                     idp_key).value();
    net::saml::config c;
    c.entity_id = "https://app.example.com/saml";
    c.acs_url = "https://app.example.com/saml/acs";
    c.idp.entity_id = "https://idp.example.com";
    c.idp.sso_redirect_url = "https://idp.example.com/sso";
    c.idp.signing.push_back(idp_cert);
    net::saml::service_provider sp(c);
    auto request = sp.login();
    // what the IdP answers: an assertion signed by its key, in a Response
    string soon = (time::now() + 5 * minute).to_string();
    string assertion = string::concat(
        "<saml:Assertion xmlns:saml=\"urn:oasis:names:tc:SAML:2.0:assertion\"",
        " ID=\"_a1\" Version=\"2.0\" IssueInstant=\"", time::now().to_string(), "\">",
        "<saml:Issuer>https://idp.example.com</saml:Issuer>",
        "<saml:Subject><saml:NameID>alice@example.com</saml:NameID>",
        "<saml:SubjectConfirmation Method=\"urn:oasis:names:tc:SAML:2.0:cm:bearer\">",
        "<saml:SubjectConfirmationData Recipient=\"https://app.example.com/saml/acs\"",
        " NotOnOrAfter=\"", soon, "\" InResponseTo=\"", request.request_id, "\"/>",
        "</saml:SubjectConfirmation></saml:Subject>",
        "<saml:Conditions NotOnOrAfter=\"", soon, "\"><saml:AudienceRestriction>",
        "<saml:Audience>https://app.example.com/saml</saml:Audience>",
        "</saml:AudienceRestriction></saml:Conditions>",
        "<saml:AttributeStatement><saml:Attribute Name=\"role\">",
        "<saml:AttributeValue>admin</saml:AttributeValue></saml:Attribute>",
        "</saml:AttributeStatement></saml:Assertion>");
    crypto::xmldsig::sign_options so;
    so.id = "_a1";
    so.insert_after = "Issuer";
    string signed_assertion = crypto::xmldsig::sign_enveloped(assertion, idp_key, so).value();
    string response = string::concat(
        "<samlp:Response xmlns:samlp=\"urn:oasis:names:tc:SAML:2.0:protocol\"",
        " ID=\"_r1\" Version=\"2.0\" InResponseTo=\"", request.request_id, "\"",
        " Destination=\"https://app.example.com/saml/acs\"><samlp:Status>",
        "<samlp:StatusCode Value=\"urn:oasis:names:tc:SAML:2.0:status:Success\"/>",
        "</samlp:Status>", signed_assertion, "</samlp:Response>");
    string posted = encoding::base64::standard.encode(response);
    auto a = sp.accept(posted, "", {request.request_id}).value();
    println("{} {}", a.attribute("role").size(), a.attribute("department").size());
}
```

Output:

```text
1 0
```

## See also

- [assertion](README.md)
