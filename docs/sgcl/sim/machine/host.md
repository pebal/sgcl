[sgcl](../../README.md) › [sim](../README.md) › [machine](README.md)

# sgcl::sim::machine::host

```cpp
net::simulated_network::host host() const;
```

Returns the machine's host of the run's network, for its links and partitions.

## Parameters

None.

## Return value

The [host](../../net/simulated_network-host/README.md).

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

int main() {
    sim::run(1, [](sim::world w) -> async::task<> {
        auto m = w.add_machine("m");
        println("{}", m.host().address().to_string());
        co_return;
    });
}
```

Output:

```text
10.0.0.2
```

## See also

- [sgcl::sim::machine](README.md)
