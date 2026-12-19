[sgcl](../../README.md) › [net](../README.md) › [ip_set](README.md)

# sgcl::net::ip_set::empty

```cpp
bool empty() const noexcept;
```

Whether the set holds no address.

## Parameters

None.

## Return value

`true` for the empty set.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::ip_set s("10.0.0.0/8");
    println("{}", s.empty());
    s.remove(net::ip_network("0.0.0.0/0"));
    println("{}", s.empty());
}
```

Output:

```text
false
true
```

## See also

- [clear](clear.md)
- [ip_set](README.md)
