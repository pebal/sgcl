[sgcl](../../../README.md) › [net](../../README.md) › [saml](../README.md) › [service_provider](README.md)

# sgcl::net::saml::service_provider::accept_logout_response, async_accept_logout_response

```cpp
expected<void, io::error> accept_logout_response(const net::http::request& req,                                         // (1)
                                                 const vector<string>& request_ids = {}) const;
async::task<expected<void, io::error>> async_accept_logout_response(net::http::request req,                             // (2)
                                                                    vector<string> request_ids = {}) const noexcept;
```

The IdP's LogoutResponse to the SP's [logout](logout.md) checked: its signature (by HTTP-Redirect over the query read once, each parameter of SAML at most once and no SAMLRequest beside it; by HTTP-POST over the whole message), its Issuer, its Destination (required, the SLO), its InResponseTo among `request_ids`, its status.

`accept_logout_response` waits on the calling thread; a task awaits `async_accept_logout_response`.

## Parameters

| Parameter | Description |
|---|---|
| `req` | the request the SLO route got |
| `request_ids` | the ids of the logouts sent |

## Return value

Nothing on Success; `net::errc::malformed_saml`, `net::errc::saml_rejected` with the status.

## Complexity

Linear in the response.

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
    auto r = sp.accept_logout_response(net::http::test_request("GET", "/saml/slo"));
    println("{}", r.has_value());
}
```

Output:

```text
false
```

## See also

- [logout](logout.md)
- [service_provider](README.md)
