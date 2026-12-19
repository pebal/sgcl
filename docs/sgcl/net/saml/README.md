[sgcl](../../README.md) › [net](../README.md) › saml

# sgcl::net::saml

```cpp
#include <sgcl/net/saml.h>   // namespace sgcl::net::saml
```

SAML 2.0 for a Service Provider: sign-in through an organization's identity provider — Okta, Entra ID, ADFS,
Keycloak, Shibboleth — where OpenID Connect ([oidc](../oidc/README.md)) is not offered. A
[service_provider](service_provider/README.md) sends the browser to the IdP with an AuthnRequest (the HTTP-Redirect
or the HTTP-POST binding), takes the Response the IdP posts back to its Assertion Consumer Service, verifies it and
gives the [assertion](assertion/README.md): who signed in, their session, their attributes. Single Logout runs both
ways. The SP's metadata is written for the IdP's administrator, the IdP's read from its own. Go and Python have no
SAML in their standard libraries; their packages (crewjam/saml, python3-saml) are what this replaces.

The verification reads only what the XML signature covers ([crypto::xmldsig](../../crypto/xmldsig.md) gives
the signed node, never "the document is valid"): a Response into which an attacker wraps a forged assertion beside
the signed one — the signature wrapping attacks that broke many SAML libraries — gives the attacker nothing, since
the forged node is never read.

## The rules

1. The program keeps the ids of the requests it sent (in the user's session) and gives them back to
   [accept](service_provider/accept.md); a Response answering no request of them is refused, and so is an
   unsolicited one while ids are given.
2. An assertion is taken once: its id is kept by a [replay_cache](replay_cache/README.md) until it expires. So is
   an IdP's LogoutRequest, taken only within three minutes of its IssueInstant (and the clock's skew). A cache full
   of ids not yet expired refuses a new one with `net::errc::saml_replay_cache_full` and drops none it holds.
3. What is read is what the signature covers. By HTTP-Redirect the query is read once: SAMLRequest or SAMLResponse
   (one of the two), RelayState, SigAlg and Signature at most once each, none of their names escaped — the message
   read is the item signed, never another of the same name. By HTTP-POST a logout message's signature covers the
   whole message. A logout message names its Destination, the SLO.
4. An assertion names the SP in an AudienceRestriction and its subject in a NameID (an EncryptedID or a BaseID is
   refused); a signed Response names its Destination (SAML Profiles §4.1.4.2, Bindings §3.5.5.2).
5. The IdP's certificates are the program's to trust: those of its metadata, read over HTTPS from the IdP or pinned.
6. Assertions encrypted with XML Encryption are refused: the IdP is set to sign, not to encrypt.

## Classes

| Class | Header | Description |
|---|---|---|
| [assertion](assertion/README.md) | `saml.h` | what a sign-in gives: the subject, the session, the attributes, the signed node |
| [config](config.md) | `saml.h` | the SP's settings: its entity id, its ACS and SLO, the IdP, its key |
| [identity_provider](identity_provider/README.md) | `saml.h` | an IdP as its metadata describes it |
| [logout_request](logout_request.md) | `saml.h` | an IdP's LogoutRequest: whom to log out, and the answer to send |
| [outgoing](outgoing.md) | `saml.h` | a message to send through the browser: a URL or a page, and the request's id |
| [replay_cache](replay_cache/README.md) | `saml.h` | the ids of the assertions and LogoutRequests taken, until they expire |
| [service_provider](service_provider/README.md) | `saml.h` | a Service Provider: metadata, sign-in, logout |

## See also

- [crypto::xmldsig](../../crypto/xmldsig.md), [oidc](../oidc/README.md)
- OASIS SAML 2.0 Core, Bindings, Profiles, Metadata; `tests/net/saml/` (an IdP written in the test, the signature
  wrapping attacks XSW1–XSW8)
