[sgcl](../../../README.md) › [net](../../README.md) › [mta_sts](../README.md) › [cache](README.md)

# sgcl::net::mta_sts::cache::clear

```cpp
void clear() const noexcept;
```

Every policy dropped: the next deliveries look them up again.

## Parameters

None.

## Return value

None.

## Complexity

Linear in the policies kept.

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
    c.clear();
    println("{}", c.size());
}
```

Output:

```text
0
```

## See also

- [erase](erase.md)
- [cache](README.md)
