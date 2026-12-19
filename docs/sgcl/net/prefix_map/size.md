[sgcl](../../README.md) › [net](../README.md) › [prefix_map](README.md)

# sgcl::net::prefix_map\<T\>::size

```cpp
size_t size() const noexcept;
```

The number of entries: of networks that are keys.

## Parameters

None.

## Return value

The number.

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
    net::prefix_map<int> m = {{net::ip_network("10.0.0.0/8"), 1}, {net::ip_network("10.0.0.0/16"), 2}};
    println("{}", m.size());
}
```

Output:

```text
2
```

## See also

- [empty](empty.md)
- [prefix_map](README.md)
