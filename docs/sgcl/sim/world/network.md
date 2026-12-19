[sgcl](../../README.md) › [sim](../README.md) › [world](README.md)

# sgcl::sim::world::network

```cpp
net::simulated_network& network() const;
```

Returns the run's [simulated network](../../net/simulated_network/README.md), installed for the run:
its machines' hosts, their [links](../../net/simulated_network/set_link.md),
[partitions](../../net/simulated_network/partition.md) and [heals](../../net/simulated_network/heal.md). Its draws
come from the run's seed.

## Parameters

None.

## Return value

The network, the run's for the length of the run.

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
#include <sgcl/sim.h>

using namespace sgcl;
using namespace std::chrono_literals;

async::task<> cut(sim::world w) {
    auto server = w.add_machine("server");
    auto l = co_await server.run(net::tcp::async_listen(":7"));
    w.network().partition(w.main_machine().host(), server.host());
    auto c = co_await net::tcp::async_connect("server:7");
    println("{}", c ? "connected" : "timed out: " + c.error().message());
}

int main() {
    sim::run(1, cut, {.faults = fault::none});
}
```

Output:

```text
timed out: dial tcp server:7 (its only address: 10.0.0.2:7: Operation timed out): Operation timed out
```

## See also

- [sgcl::sim::world](README.md)
