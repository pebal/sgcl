[sgcl](../../README.md) › [net](../README.md) › [simulated_network](../simulated_network/README.md) › [host](README.md)

# sgcl::net::simulated_network::host::address

```cpp
ip_address address() const;
```

Returns the host's address: the one [add_host](../simulated_network/add_host.md) gave it, `10.0.0.1` for the main
host. A connection the host makes to another has it as its local address, and the other's accept sees it as the
remote one. The host's loopback, `127.0.0.1` and `::1`, is not this address.

## Parameters

None.

## Return value

The address.

## Complexity

Constant.

## Exceptions

`std::logic_error` when the handle is empty (default-constructed).

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::simulated_network sim;
    auto a = sim.add_host("a");
    auto b = sim.add_host("b", net::ip_address("2001:db8::7"));
    println("{} {} {}", sim.main_host().address(), a.address(), b.address());
}
```

Output:

```text
10.0.0.1 10.0.0.2 2001:db8::7
```

## See also

- [name](name.md): the host's name
- [sgcl::net::simulated_network::host](README.md)
