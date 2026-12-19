[sgcl](../../README.md) › [net](../README.md) › [prefix_map](README.md)

# sgcl::net::prefix_map\<T\>::clear

```cpp
void clear();
```

Every entry out.

## Parameters

None.

## Return value

None.

## Complexity

Linear in the entries and the nodes.

## Exceptions

What the destructor of `T` throws; none when it is noexcept.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::prefix_map<string> m = {{net::ip_network("10.0.0.0/8"), "a"}};
    m.clear();
    println("{} {}", m.size(), m.contains(net::ip_address("10.0.0.1")));
}
```

Output:

```text
0 false
```

## See also

- [erase](erase.md)
- [prefix_map](README.md)
