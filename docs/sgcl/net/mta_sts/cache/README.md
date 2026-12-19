[sgcl](../../../README.md) › [net](../../README.md) › [mta_sts](../README.md)

# sgcl::net::mta_sts::cache

```cpp
#include <sgcl/net/mta_sts.h>   // or <sgcl/net/smtp.h>

namespace sgcl::net::mta_sts {
    class cache;
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::mta_sts::cache` holds the policies a sender keeps (RFC 8461 §5.1): each domain's until its `max_age`
passes, fetched again when the domain's record names another id, and applied from here when the record or the fetch
fails — which is what makes MTA-STS a protection: an attacker who blocks the lookup meets the policy kept from
before. [smtp::deliver](../../smtp/deliver.md) uses the process's cache unless its
[options](../../smtp/options.md) name one; [get](get.md) is the same decision for a program's own delivery.

## Rules

- A handle of one word whose state is made by the constructor: a copy is the same cache, and so is the cache moved
  from (a move copies the word); none is empty, an `atomic<cache>` made with nothing holding a cache of its own. It is
  safe from many threads.
- At most `capacity` domains are kept; past it the policy soonest to expire goes, after the expired ones.
- Nothing is written to disk: a program that wants its policies across restarts saves [policies](policies.md) and
  puts them back with [insert](insert.md).

## How it works

The policies lie in two ordered indexes under the cache's mutex: by domain, and by the time each expires (its
`fetched` plus its `max_age`; never, for a policy the program made with no `fetched`). [find](find.md),
[insert](insert.md) and [erase](erase.md) each cost `O(log n)` for `n` policies kept; an insert at the capacity
evicts the front of the order by expiry, the policy soonest to expire (of two, the domain first in order), also in
`O(log n)`. An expired policy is dropped from both indexes when [find](find.md) meets it, and every expired one at the
front of the order when [insert](insert.md), [size](size.md) or [policies](policies.md) runs, each in `O(log n)`: no
index keeps a policy evicted or expired. A policy costs its own fields and an entry in each index: about 212 bytes of
managed memory for a policy of a domain of some 16 characters and no MX pattern, each pattern its string more.
Nothing waits but for the mutex, held for one operation.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](cache.md) | an empty cache of a capacity, or a copy that shares one |
| `(destructor)` | drops the handle |
| `operator=` | the handle of another cache |
| [find](find.md) | the policy kept for a domain |
| [insert](insert.md) | a policy kept under its domain |
| [erase](erase.md) | a domain's policy dropped |
| [policies](policies.md) | every policy kept |
| [size](size.md) | how many are kept |
| [capacity](capacity.md) | how many may be kept |
| [clear](clear.md) | everything dropped |
| [get, async_get](get.md) | the policy that applies to a domain now: kept, or fetched and kept |
| [operator==](operator_cmp.md) | whether two handles are the same cache |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/smtp.h>

using namespace sgcl;

int main() {
    net::mta_sts::cache c(100);
    net::mta_sts::policy p("version: STSv1\nmode: enforce\nmx: mx.example.com\nmax_age: 86400\n");
    p.domain = "example.com";
    c.insert(p);
    println("{} {}", c.size(), c.find("EXAMPLE.com")->mx[0]);
}
```

Output:

```text
1 mx.example.com
```

## See also

- [policy](../policy/README.md)
- [smtp::options](../../smtp/options.md)
- [mta_sts](../README.md)
