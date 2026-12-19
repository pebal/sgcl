[sgcl](../../../README.md) › [net](../../README.md) › [saml](../README.md) › [service_provider](README.md)

# sgcl::net::saml::service_provider::accept_logout, async_accept_logout

```cpp
expected<logout_request, io::error> accept_logout(const net::http::request& req) const;                         // (1)
async::task<expected<logout_request, io::error>> async_accept_logout(net::http::request req) const noexcept;    // (2)
```

A LogoutRequest of the IdP's at the SLO verified — by HTTP-Redirect its signature over the query, read once (SAMLRequest, RelayState, SigAlg and Signature each at most once, no SAMLResponse beside it, no name escaped: the message read is the item signed), by HTTP-POST its enveloped signature over the whole message, under one of the IdP's certificates —, its Issuer, its Destination (required, the SLO: a signed message names it, Bindings §3.4.5.2) and time checked, and read, a NameID required (an EncryptedID or a BaseID is refused); with it the LogoutResponse (Success) to send the browser back with once the program has ended the sessions.

A LogoutRequest is taken once and only near its time: its IssueInstant at most three minutes old and not ahead of the clock (each within `clock_skew`), its ID then kept by the service provider's [replay_cache](../replay_cache/README.md); a second one of the same ID is refused as a replay.

`accept_logout` waits on the calling thread; a task awaits `async_accept_logout`.

## Parameters

| Parameter | Description |
|---|---|
| `req` | the request the SLO route got |

## Return value

The [logout_request](../logout_request.md); `net::errc::malformed_saml` (no message, not XML, not a LogoutRequest), `net::errc::saml_rejected` (an unsigned request, a parameter twice or escaped, a signature over less than the message, an IssueInstant out of its time, a replay among them); `net::errc::saml_replay_cache_full` for a verified LogoutRequest the [replay cache](../replay_cache/README.md) has no room for, its capacity of ids not yet expired; `io::errc::closed` when the config's identity is
[closed](../../tls/identity/close.md) and the LogoutResponse cannot be signed.

## Complexity

Linear in the request; a signature's verification.

## Exceptions

- (1) `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.
- (2) None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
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
    auto r = sp.accept_logout(net::http::test_request("GET", "/saml/slo"));
    println("{}", r.error().message());
}
```

Output:

```text
saml a query without SAMLRequest or SAMLResponse: malformed SAML message
```

## See also

- [logout_request](../logout_request.md)
- [service_provider](README.md)
