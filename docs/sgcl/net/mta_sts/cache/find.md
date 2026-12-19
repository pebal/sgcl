[sgcl](../../../README.md) › [net](../../README.md) › [mta_sts](../README.md) › [cache](README.md)

# sgcl::net::mta_sts::cache::find

```cpp
optional<policy> find(string_view domain) const;
```

The policy kept for the domain while it has not expired; an expired one is dropped as it is found. The domain is
compared in lower case, a final dot passed over.

## Parameters

| Parameter | Description |
|---|---|
| `domain` | the policy domain |

## Return value

The policy, or `nullopt` when none is kept.

## Complexity

Logarithmic in the policies kept.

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
    println("{} {}", c.find("example.com.").has_value(), c.find("example.org").has_value());
}
```

Output:

```text
true false
```

## See also

- [insert](insert.md), [get](get.md)
- [cache](README.md)
