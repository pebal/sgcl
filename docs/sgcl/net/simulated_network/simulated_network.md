[sgcl](../../README.md) › [net](../README.md) › [simulated_network](README.md)

# sgcl::net::simulated_network::simulated_network

```cpp
simulated_network();                                     // (1)
explicit simulated_network(const options& o);            // (2)
simulated_network(const simulated_network&) = delete;    // (3)
```

1. A network of the default [options](../simulated_network-options.md): seed 1, paths without delay or loss.
2. A network of the options given: the seed of every draw, the [link](../simulated_network-link.md) of every path
   [set_link](set_link.md) does not set, the buffer of a connection's direction and of a UDP socket's queue, how long a
   connect waits across a partition.
3. Not copyable, nor movable: the network belongs to its scope, whose end uninstalls it.

Either has one host, the [main host](main_host.md), `"main"` at `10.0.0.1`, and is not yet
[installed](install.md).

## Parameters

| Parameter | Description |
|---|---|
| `o` | the options |

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;
using namespace std::chrono_literals;

int main() {
    net::simulated_network::options o;
    o.seed = 42;
    o.default_link.latency = 20ms;
    net::simulated_network sim(o);
    auto main_host = sim.main_host();
    println("{} {} {}", main_host.name(), main_host.address(), sim.installed());
}
```

Output:

```text
main 10.0.0.1 false
```

## See also

- [options](../simulated_network-options.md): what a network is made with
- [install](install.md): the network in use
- [sgcl::net::simulated_network](README.md)
