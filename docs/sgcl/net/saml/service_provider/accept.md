[sgcl](../../../README.md) › [net](../../README.md) › [saml](../README.md) › [service_provider](README.md)

# sgcl::net::saml::service_provider::accept, async_accept

```cpp
expected<assertion, io::error> accept(string_view saml_response, const string& relay_state = {},             // (1)
                                      const vector<string>& request_ids = {}) const;
expected<assertion, io::error> accept(const net::http::request& req,                                         // (2)
                                      const vector<string>& request_ids = {}) const;
async::task<expected<assertion, io::error>> async_accept(net::http::request req,                             // (3)
                                                         vector<string> request_ids = {}) const noexcept;
```

The IdP's Response verified (Profiles §4.1.4). The signature of the assertion (and of the Response when it has one)
under one of the IdP's certificates; from then on only the nodes the signatures cover are read. The Response: its
status Success, its Issuer the IdP's, its Destination the ACS (required when the Response is signed, Bindings
§3.5.5.2), its InResponseTo among `request_ids` (an IdP-initiated Response, without one, only when `request_ids` is
empty). The assertion: its Issuer, its Conditions in time (within `clock_skew`) with at least one AudienceRestriction
and the SP among every one (Profiles §4.1.4.2), a NameID that is not empty (an EncryptedID or a BaseID is refused), a
bearer SubjectConfirmation for the ACS in time and for one of the requests, its session not ended; then its id not
taken before.

1. The Response from its fields, as the program read them: it waits on nothing.
2. The same from the request the ACS route got: its form is read up to the bound of an HTTP form, 10 MB
   (`net::errc::body_too_large` past it, before any SAML check), SAMLResponse and RelayState taken from it, and the
   Response verified as (1) does; it waits on the calling thread for the body.
3. The same in a task, which awaits it: `co_await async_accept(req, ids)`.

- (1–3) The Response is held to two bounds before it is parsed: its base64 text at most 2 MB, the message it decodes
  to at most 1 MB; past either, `net::errc::malformed_saml` ("a message past 1 MB").
- (2–3) A request whose form does not read fails with the form's error; one without SAMLResponse, or with an empty
  one, with `net::errc::malformed_saml` ("a request without SAMLResponse").

## Parameters

| Parameter | Description |
|---|---|
| `saml_response` | the SAMLResponse field, base64 |
| `relay_state` | the RelayState field |
| `request_ids` | the ids of the requests sent in this user's session |
| `req` | the request the ACS route got: a POST of the form SAMLResponse and RelayState, at most 10 MB |

## Return value

The [assertion](../assertion/README.md); `net::errc::malformed_saml` (not base64, not a Response, past 2 MB of base64
or 1 MB decoded; (2–3) no SAMLResponse in the form) or `net::errc::saml_rejected` with the reason;
`net::errc::saml_replay_cache_full` for a verified assertion the [replay cache](../replay_cache/README.md) has no room
for, its capacity of ids not yet expired; (2–3)
`net::errc::body_too_large` for a form past 10 MB, and the error of a form that does not read.

## Complexity

Linear in the Response (in the form, for (2–3)); a signature's verification each.

## Exceptions

- (1), (3) None.
- (2) `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net/saml.h>
#include <sgcl/net.h>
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
    // the browser posts it to the ACS route, as the form of an HTML page
    net::query_params form;
    form.add("SAMLResponse", posted);
    form.add("RelayState", "/dashboard");
    auto acs = net::http::test_request("POST", "https://app.example.com/saml/acs", form.to_string());
    acs.set_header("Content-Type", "application/x-www-form-urlencoded");
    auto a = sp.accept(acs, {request.request_id}).value();
    println("{} {}", a.issuer, a.relay_state);
    println("{}", sp.accept(posted, "", {"_another"}).error().message());
}
```

Output:

```text
https://idp.example.com /dashboard
saml InResponseTo is not among the requests: SAML message rejected
```

## See also

- [login](login.md), [assertion](../assertion/README.md)
- [service_provider](README.md)
