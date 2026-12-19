[sgcl](../../README.md) › [net](../README.md) › [prefix_map](README.md)

# sgcl::net::prefix_map\<T\>::empty

```cpp
bool empty() const noexcept;
```

Whether the map has no entry.

## Parameters

None.

## Return value

`true` for no entry.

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
    net::prefix_map<int> m;
    println("{}", m.empty());
}
```

Output:

```text
true
```

## See also

- [size](size.md)
- [prefix_map](README.md)
