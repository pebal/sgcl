[sgcl](../../README.md) › [net](../README.md) › [simulated_network](README.md)

# sgcl::net::simulated_network::installed

```cpp
bool installed() const noexcept;
```

Checks whether this network is the one the module's TCP, UDP and lookups go to.

## Parameters

None.

## Return value

`true` between [install](install.md) and [uninstall](uninstall.md), `false` otherwise.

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
    println("{}", sim.installed());
    sim.install();
    println("{}", sim.installed());
}
```

Output:

```text
false
true
```

## See also

- [install](install.md), [uninstall](uninstall.md)
- [sgcl::net::simulated_network](README.md)
