[sgcl](../../README.md) › [net](../README.md) › [simulated_network](../simulated_network/README.md) › [host](README.md)

# sgcl::net::simulated_network::host::crash

```cpp
void crash(io::crash_kind k = io::crash_kind::power) const;
```

Takes the host down. A process crash closes its sockets as a process's end does: a peer reads the end, or
`ECONNRESET` where bytes it sent were unread there, a latency later; its listeners are gone (a connect is refused),
its UDP sockets closed. A power loss makes the host silent until [restart](restart.md): a segment or a connect to it
waits (the connect until `connect_timeout`, then `ETIMEDOUT`), nothing comes back, and what it had on its way out is
lost. Either way its ports are free again.

## Parameters

| Parameter | Description |
|---|---|
| `k` | the kind of crash ([crash_kind](../../io/crash_kind.md)) |

## Return value

None.

## Complexity

Linear in the host's sockets.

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
    auto server = sim.add_host("server");
    auto l = server.run(net::tcp::async_listen(":7")).wait();
    server.crash(io::crash_kind::process);
    auto c = net::tcp::connect("server:7");
    println("{}", c ? "connected" : c.error().message());
}
```

Output:

```text
dial tcp server:7 (its only address: 10.0.0.2:7: Connection refused): Connection refused
```

## See also

- [restart](restart.md), [is_up](is_up.md)
- [sim::machine::crash](../../sim/machine/crash.md)
- [sgcl::net::simulated_network::host](README.md)
