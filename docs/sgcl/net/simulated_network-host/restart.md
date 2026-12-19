[sgcl](../../README.md) › [net](../README.md) › [simulated_network](../simulated_network/README.md) › [host](README.md)

# sgcl::net::simulated_network::host::restart

```cpp
void restart() const;
```

Brings a host up again after a power loss, with no sockets: what waited for it (a connect, held segments)
goes on, and a connection of before is answered at its next segment with a reset (RFC 9293: a segment for a
connection that does not exist), so its peer reads `ECONNRESET`. A host that is up: nothing.

## Parameters

None.

## Return value

None.

## Complexity

Linear in the network's connections.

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
    sim.install();
    auto h = sim.add_host("h");
    h.crash(io::crash_kind::power);
    println("{}", h.is_up());
    h.restart();
    println("{}", h.is_up());
}
```

Output:

```text
false
true
```

## See also

- [crash](crash.md)
- [sgcl::net::simulated_network::host](README.md)
