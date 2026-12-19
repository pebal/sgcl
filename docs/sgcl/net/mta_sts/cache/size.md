[sgcl](../../../README.md) › [net](../../README.md) › [mta_sts](../README.md) › [cache](README.md)

# sgcl::net::mta_sts::cache::size

```cpp
size_t size() const noexcept;
```

How many domains have a live policy kept: the expired ones are dropped first.

## Parameters

None.

## Return value

The count.

## Complexity

Constant, and logarithmic in the policies kept for each expired one dropped.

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
    println("{}", c.size());
    c.insert(p);
    println("{}", c.size());
}
```

Output:

```text
0
1
```

## See also

- [capacity](capacity.md)
- [cache](README.md)
