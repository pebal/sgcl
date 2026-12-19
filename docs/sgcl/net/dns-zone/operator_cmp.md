[sgcl](../../README.md) › [net](../README.md) › [dns](../dns/README.md) › [zone](README.md)

# sgcl::net::operator==, operator!= (sgcl::net::dns::zone)

```cpp
friend bool operator==(const zone& a, const zone& b) noexcept;
```

Checks whether `a` and `b` hold the same version: copies of one handle. Two zones made alike are two versions;
an [apply](apply.md) makes another. `a != b` is `!(a == b)`, rewritten by the compiler.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the handles |

## Return value

`true` when they hold the same version, or both none.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/dns_server.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::dns::zone a("x.test.", {});
    net::dns::zone b = a;
    println("{} {}", a == b, a == net::dns::zone("x.test.", {}));
}
```

Output:

```text
true false
```

## See also

- [sgcl::net::dns::zone](README.md)
