[sgcl](../../README.md) › [net](../README.md) › [dns](../dns/README.md) › [name_server](README.md)

# sgcl::net::operator==, operator!= (sgcl::net::dns::name_server)

```cpp
friend bool operator==(const name_server& a, const name_server& b) noexcept;
```

Checks whether `a` and `b` are handles of the same server. `a != b` is `!(a == b)`, rewritten by the compiler.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the handles |

## Return value

`true` when they are the same server.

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
    net::dns::name_server a;
    net::dns::name_server b = a;
    println("{} {}", a == b, a == net::dns::name_server());
}
```

Output:

```text
true false
```

## See also

- [sgcl::net::dns::name_server](README.md)
