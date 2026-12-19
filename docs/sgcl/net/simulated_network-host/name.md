[sgcl](../../README.md) › [net](../README.md) › [simulated_network](../simulated_network/README.md) › [host](README.md)

# sgcl::net::simulated_network::host::name

```cpp
string name() const;
```

Returns the host's name as the network keeps it, in lower case and without a trailing dot: what a lookup finds the
host by, whatever the case it is written in.

## Parameters

None.

## Return value

The name.

## Complexity

Linear in the name's length.

## Exceptions

`std::logic_error` when the handle is empty (default-constructed).

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::simulated_network sim;
    auto h = sim.add_host("Primary.DB.");
    println("{}", h.name());
}
```

Output:

```text
primary.db
```

## See also

- [address](address.md): the host's address
- [sgcl::net::simulated_network::host](README.md)
