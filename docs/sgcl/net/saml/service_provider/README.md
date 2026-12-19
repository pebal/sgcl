[sgcl](../../../README.md) › [net](../../README.md) › [saml](../README.md)

# sgcl::net::saml::service_provider

```cpp
#include <sgcl/net/saml.h>

namespace sgcl::net::saml {
    class service_provider;
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::saml::service_provider` is a Service Provider of SAML 2.0 (the Web Browser SSO profile and Single
Logout): its [metadata](metadata.md), its requests of sign-in ([login](login.md), [login_post](login_post.md)) and
of logout ([logout](logout.md)), and the IdP's messages verified: a Response at the ACS ([accept](accept.md)), a
LogoutRequest ([accept_logout](accept_logout.md)), a LogoutResponse
([accept_logout_response](accept_logout_response.md)).

## Rules

- A handle of one word whose state is made by the constructor: a copy is the same SP. It is safe from many tasks
  and threads.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](service_provider.md) | an SP of its settings, or a copy that shares one |
| `operator=` | the handle of another SP |
| [metadata](metadata.md) | the SP's metadata |
| [login](login.md) | a sign-in by HTTP-Redirect |
| [login_post](login_post.md) | a sign-in by HTTP-POST |
| [accept, async_accept](accept.md) | the IdP's Response verified, from its fields or from the request the ACS route got: the assertion |
| [logout](logout.md) | a logout at the IdP |
| [accept_logout, async_accept_logout](accept_logout.md) | the IdP's LogoutRequest verified, and its answer |
| [accept_logout_response, async_accept_logout_response](accept_logout_response.md) | the IdP's LogoutResponse checked |
| [settings](settings.md) | the settings |
| [operator==](operator_cmp.md) | whether two handles are the same SP |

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
    println("{}", request.url.as_string_view().starts_with("https://idp.example.com/sso?SAMLRequest="));
    auto a = sp.accept(posted, "", {request.request_id});
    println("{}", a->name_id);
    println("{}", sp.accept(posted, "", {request.request_id}).error().message());
}
```

Output:

```text
true
alice@example.com
saml the Assertion was taken before (replay): SAML message rejected
```

## See also

- [config](../config.md), [assertion](../assertion/README.md)
- [saml](../README.md)
