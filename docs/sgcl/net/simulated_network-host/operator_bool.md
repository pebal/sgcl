[sgcl](../../README.md) › [net](../README.md) › [simulated_network](../simulated_network/README.md) › [host](README.md)

# sgcl::net::simulated_network::host::operator bool

```cpp
explicit operator bool() const noexcept;
```

Checks whether the handle holds a host: `false` for one made by the default constructor or moved from.

## Parameters

None.

## Return value

`true` when the handle holds a host.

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
    net::simulated_network sim;
    net::simulated_network::host h;
    println("{}", static_cast<bool>(h));
    h = sim.add_host("cache");
    println("{}", static_cast<bool>(h));
}
```

Output:

```text
false
true
```

## See also

- [(constructor)](simulated_network-host.md): a handle that holds none
- [sgcl::net::simulated_network::host](README.md)
