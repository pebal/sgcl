[sgcl](../../../README.md) › [net](../../README.md) › [saml](../README.md) › [service_provider](README.md)

# sgcl::net::saml::service_provider::operator==

```cpp
friend bool operator==(const service_provider& a, const service_provider& b) noexcept;
```

Whether two handles are the same SP.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the handles |

## Return value

`true` for the same SP.

## Complexity

Constant.

## Exceptions

None.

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
    net::saml::service_provider other(c);
    println("{}", sp == other);
}
```

Output:

```text
false
```

## See also

- [service_provider](README.md)
