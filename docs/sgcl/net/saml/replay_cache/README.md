[sgcl](../../../README.md) › [net](../../README.md) › [saml](../README.md)

# sgcl::net::saml::replay_cache

```cpp
#include <sgcl/net/saml.h>

namespace sgcl::net::saml {
    class replay_cache;
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::saml::replay_cache` holds the ids of the assertions a [service_provider](../service_provider/README.md)
took, each until it expires, so that an assertion captured on the way is not taken twice (Profiles §4.1.4.5); and
the ids of the IdP's LogoutRequests it took, so that a captured one does not end a session again. An SP without one
of its own has its own; several SPs, or several threads' copies of one, share one by giving the same.

## Rules

- A handle of one word whose state is made by the constructor; copies are the same cache, safe from many threads.
- In memory only: an SP of several processes needs them behind one door (a sticky balancer) or its own store.
- An id is held until its message expires (an assertion's at the sooner of its NotOnOrAfter, an hour without one, and
  its bearer confirmation's; a LogoutRequest's three minutes after its IssueInstant; each with the clock's skew); the expired ids leave first. A cache
  that still holds its capacity of unexpired ids refuses the new assertion or LogoutRequest with
  `net::errc::saml_replay_cache_full`, never dropping an id it holds: dropping one would let its message be taken
  again. Only assertions and LogoutRequests that verified under the IdP's certificates fill it; an IdP that sends more
  than the capacity within their lifetimes needs a larger one.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](replay_cache.md) | a cache of a capacity, or a copy that shares one |
| [size](size.md) | the ids held |
| [clear](clear.md) | every id dropped |
| [operator==](operator_cmp.md) | whether two handles are the same cache |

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
    net::saml::replay_cache seen(10000);
    net::saml::service_provider sp(c, seen);
    println("{}", seen.size());
}
```

Output:

```text
0
```

## See also

- [service_provider::accept](../service_provider/accept.md)
- [saml](../README.md)
