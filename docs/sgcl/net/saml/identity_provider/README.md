[sgcl](../../../README.md) › [net](../../README.md) › [saml](../README.md)

# sgcl::net::saml::identity_provider

```cpp
#include <sgcl/net/saml.h>

namespace sgcl::net::saml {
    struct identity_provider {
        string entity_id;
        string sso_redirect_url;
        string sso_post_url;
        string slo_redirect_url;
        string slo_post_url;
        vector<crypto::x509::certificate> signing;
        bool want_requests_signed = false;

        static expected<identity_provider, io::error> parse(string_view metadata_xml);
        static expected<identity_provider, io::error> fetch(const string& url, const net::http::client& c = {});
        static async::task<expected<identity_provider, io::error>> async_fetch(string url, net::http::client c = {}) noexcept;
    };
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::saml::identity_provider` is an IdP as its metadata describes it (SAML Metadata §2.4.3): its entity id,
where it takes sign-ins and logouts by binding, and the certificates it signs with — the only keys a
[service_provider](../service_provider/README.md) verifies its messages under.

## Member objects

| Member | Description |
|---|---|
| `entity_id` | the IdP's entity id, the Issuer of its messages |
| `sso_redirect_url`, `sso_post_url` | SingleSignOnService by HTTP-Redirect and by HTTP-POST; empty when not offered |
| `slo_redirect_url`, `slo_post_url` | SingleLogoutService by binding |
| `signing` | its signing certificates (KeyDescriptor `use="signing"` or of no use) |
| `want_requests_signed` | WantAuthnRequestsSigned |

## Member functions

| Function | Description |
|---|---|
| [parse](parse.md) | an IdP of its metadata's XML |
| [fetch, async_fetch](fetch.md) | an IdP of its metadata fetched over HTTPS |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/saml.h>

using namespace sgcl;

int main() {
    auto idp = net::saml::identity_provider::parse("<x/>");
    println("{}", idp.error().message());
}
```

Output:

```text
saml metadata without an IDPSSODescriptor: malformed SAML message
```

## See also

- [config](../config.md)
- [saml](../README.md)
