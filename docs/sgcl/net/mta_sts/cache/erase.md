[sgcl](../../../README.md) › [net](../../README.md) › [mta_sts](../README.md) › [cache](README.md)

# sgcl::net::mta_sts::cache::erase

```cpp
void erase(string_view domain) const;
```

The domain's policy dropped: the next delivery to it looks the policy up again.

## Parameters

| Parameter | Description |
|---|---|
| `domain` | the policy domain |

## Return value

None.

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
    c.erase("example.com");
    println("{}", c.size());
}
```

Output:

```text
0
```

## See also

- [clear](clear.md)
- [cache](README.md)
