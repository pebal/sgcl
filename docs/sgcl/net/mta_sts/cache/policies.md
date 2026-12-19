[sgcl](../../../README.md) › [net](../../README.md) › [mta_sts](../README.md) › [cache](README.md)

# sgcl::net::mta_sts::cache::policies

```cpp
vector<policy> policies() const;
```

Every policy kept that has not expired, each with its domain, id and the time it was fetched: what a program
saves to [insert](insert.md) again after a restart.

## Parameters

None.

## Return value

The policies, in the order they were kept: a policy replaced by an insert in the place of its replacement.

## Complexity

`O(n log n)` in the policies kept: sorted into the order they were kept, each copied once.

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
    for (auto& q : c.policies()) {
        println("{} {}", q.domain, net::mta_sts::to_string(q.mode));
    }
}
```

Output:

```text
example.com enforce
```

## See also

- [insert](insert.md)
- [cache](README.md)
