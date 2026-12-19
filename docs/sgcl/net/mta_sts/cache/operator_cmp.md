[sgcl](../../../README.md) › [net](../../README.md) › [mta_sts](../README.md) › [cache](README.md)

# sgcl::net::mta_sts::cache::operator==

```cpp
friend bool operator==(const cache& a, const cache& b) noexcept;
```

Whether two handles are the same cache: a copy is, another cache of the same policies is not.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the handles |

## Return value

`true` for the same cache.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/smtp.h>

using namespace sgcl;

int main() {
    net::mta_sts::cache a;
    net::mta_sts::cache b = a;
    println("{} {}", a == b, a == net::mta_sts::cache());
}
```

Output:

```text
true false
```

## See also

- [cache](README.md)
