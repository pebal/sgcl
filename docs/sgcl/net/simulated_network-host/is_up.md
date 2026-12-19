[sgcl](../../README.md) › [net](../README.md) › [simulated_network](../simulated_network/README.md) › [host](README.md)

# sgcl::net::simulated_network::host::is_up

```cpp
bool is_up() const;
```

Checks whether the host is up: not down since a power loss. A process crash leaves the host up.

## Parameters

None.

## Return value

`true` when up.

## Complexity

Constant.

## Exceptions

`std::logic_error` when the handle is empty (default-constructed).

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;
using namespace std::chrono_literals;

int main() {
    net::simulated_network sim;
    auto h = sim.add_host("h");
    h.crash(io::crash_kind::process);
    println("{}", h.is_up());
}
```

Output:

```text
true
```

## See also

- [crash](crash.md)
- [sgcl::net::simulated_network::host](README.md)
