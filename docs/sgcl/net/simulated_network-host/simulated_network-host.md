[sgcl](../../README.md) › [net](../README.md) › [simulated_network](../simulated_network/README.md) › [host](README.md)

# sgcl::net::simulated_network::host::host

```cpp
host() noexcept;                     // (1)
host(const host& other) noexcept;    // (2), implicitly declared
host(host&& other) noexcept;         // (3), implicitly declared
```

1. A handle that holds no host: `!h`. [operator bool](operator_bool.md) and `==` work on it, and every other operation
   throws `std::logic_error` at the call; it is given a host by an assignment. A host is made by
   [add_host](../simulated_network/add_host.md).
2. A handle of the same host as `other`.
3. The same; `other` keeps holding it, a move of the word being a copy.

## Parameters

| Parameter | Description |
|---|---|
| `other` | the handle copied or moved |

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
    net::simulated_network::host none;
    println("{}", static_cast<bool>(none));
    net::simulated_network sim;
    net::simulated_network::host db = sim.add_host("db");
    net::simulated_network::host copy = db;
    println("{} {}", copy.name(), copy == db);
}
```

Output:

```text
false
db true
```

## See also

- [add_host](../simulated_network/add_host.md): a host made
- [sgcl::net::simulated_network::host](README.md)
