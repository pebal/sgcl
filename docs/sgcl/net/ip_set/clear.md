[sgcl](../../README.md) › [net](../README.md) › [ip_set](README.md)

# sgcl::net::ip_set::clear

```cpp
void clear();
```

Every address out: the set empty.

## Parameters

None.

## Return value

None.

## Complexity

Linear in the nodes held.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::ip_set s("10.0.0.0/8, ::1");
    s.clear();
    println("[{}]", s.to_string());
}
```

Output:

```text
[]
```

## See also

- [empty](empty.md)
- [ip_set](README.md)
