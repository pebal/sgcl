[sgcl](../../../README.md) › [net](../../README.md) › [saml](../README.md) › [service_provider](README.md)

# sgcl::net::saml::service_provider::service_provider

```cpp
explicit service_provider(const config& c, optional<replay_cache> replays = nullopt);    // (1)
service_provider(const service_provider&) noexcept = default;                            // (2), implicitly declared
```

1. An SP of its settings, with a [replay_cache](../replay_cache/README.md) to share, or one of its own.
2. A handle of the same SP.

## Parameters

| Parameter | Description |
|---|---|
| `c` | the [config](../config.md) |
| `replays` | the cache of the assertions taken; none: one of its own |

## Complexity

Constant.

## Exceptions

`std::invalid_argument` when the config's identity holds a key that is neither RSA nor P-256, or is
[closed](../../tls/identity/close.md).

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
    auto same = sp;
    println("{}", same == sp);
}
```

Output:

```text
true
```

## See also

- [config](../config.md)
- [service_provider](README.md)
