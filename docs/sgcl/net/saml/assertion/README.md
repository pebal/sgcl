[sgcl](../../../README.md) › [net](../../README.md) › [saml](../README.md)

# sgcl::net::saml::assertion

```cpp
#include <sgcl/net/saml.h>

namespace sgcl::net::saml {
    struct assertion {
        string id;
        string issuer;
        string name_id;
        string name_id_format;
        string session_index;
        optional<time::datetime> session_not_on_or_after;
        time::datetime authn_instant;
        string authn_context;
        vector<pair<string, vector<string>>> attributes;
        string in_response_to;
        string relay_state;
        encoding::xml signed_node;

        vector<string> attribute(string_view name) const;
    };
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::saml::assertion` is what a sign-in gives: the assertion's issuer, its subject, the session and the
attributes, every one read from the node the signature covers, which is kept as `signed_node` for what the type
does not read.

## Member objects

| Member | Description |
|---|---|
| `id` | the assertion's ID |
| `issuer` | the IdP |
| `name_id`, `name_id_format` | the subject's NameID and its Format |
| `session_index` | AuthnStatement's SessionIndex, for [logout](../service_provider/logout.md) |
| `session_not_on_or_after` | when the IdP's session ends; none when it says nothing |
| `authn_instant` | when the user authenticated |
| `authn_context` | how: AuthnContextClassRef (`urn:oasis:names:tc:SAML:2.0:ac:classes:PasswordProtectedTransport`) |
| `attributes` | the attributes by Name (and again by FriendlyName), their values in order |
| `in_response_to` | the request it answers; empty for an IdP-initiated sign-in |
| `relay_state` | the RelayState that came with it |
| `signed_node` | the Assertion element the signature covers |

## Member functions

| Function | Description |
|---|---|
| [attribute](attribute.md) | the values of an attribute |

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
    println("{} {}", a.name_id, a.attribute("role")[0]);
}
```

Output:

```text
alice@example.com admin
```

## See also

- [service_provider::accept](../service_provider/accept.md)
- [saml](../README.md)
