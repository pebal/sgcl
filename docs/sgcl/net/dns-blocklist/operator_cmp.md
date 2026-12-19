[sgcl](../../README.md) › [net](../README.md) › [dns](../dns/README.md) › [blocklist](README.md)

# sgcl::net::operator==, operator!= (sgcl::net::dns::blocklist)

```cpp
friend bool operator==(const blocklist& a, const blocklist& b) noexcept;
```

Checks whether `a` and `b` share one list: copies of one handle. `a != b` is `!(a == b)`, rewritten by the compiler.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the handles |

## Return value

`true` when they share the list.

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
    net::dns::blocklist a = net::dns::blocklist::parse("ads.example.com\n");
    net::dns::blocklist b = a;
    println("{} {}", a == b, a == net::dns::blocklist());
}
```

Output:

```text
true false
```

## See also

- [sgcl::net::dns::blocklist](README.md)
