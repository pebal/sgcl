[sgcl](../../README.md) › [net](../README.md) › [dns](../dns/README.md) › [zone](README.md)

# sgcl::net::dns::zone::operator bool

```cpp
explicit operator bool() const noexcept;
```

Checks whether the handle holds a zone: false for one made by the default constructor.

## Parameters

None.

## Return value

`true` when it holds a zone.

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
    net::dns::zone none;
    net::dns::zone some("x.test.", {});
    println("{} {}", bool(none), bool(some));
}
```

Output:

```text
false true
```

## See also

- [sgcl::net::dns::zone](README.md)
