[sgcl](../../../README.md) › [net](../../README.md) › [mta_sts](../README.md) › [cache](README.md)

# sgcl::net::mta_sts::cache::insert

```cpp
void insert(const policy& p) const;
```

The policy kept under its `domain`, in place of the one kept there: a policy the program saved
([policies](policies.md)) put back after a restart. A policy of no domain, or of a domain that is no name, is not
kept. The policies that have expired are dropped first; past the capacity, then, the policy soonest to expire goes
(of two, the domain first in order). A policy replaced counts as kept now in the order of [policies](policies.md).

## Parameters

| Parameter | Description |
|---|---|
| `p` | the policy, its `domain` set |

## Return value

None.

## Complexity

Logarithmic in the policies kept, once for the policy and once for each expired one dropped.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/smtp.h>

using namespace sgcl;

int main() {
    net::mta_sts::policy p("version: STSv1\nmode: enforce\nmx: mx.example.com\nmax_age: 86400\n");
    p.domain = "example.com";
    net::mta_sts::cache c;
    c.insert(p);
    p.domain = "";
    c.insert(p);
    println("{}", c.size());
}
```

Output:

```text
1
```

## See also

- [policies](policies.md), [erase](erase.md)
- [cache](README.md)
