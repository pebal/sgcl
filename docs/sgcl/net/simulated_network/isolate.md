[sgcl](../../README.md) › [net](../README.md) › [simulated_network](README.md)

# sgcl::net::simulated_network::isolate

```cpp
void isolate(const host& h);
```

Cuts `h` from every other host, both ways, those added later included: a machine whose cable is out. Its loopback
still works. What a cut does is as for [partition](partition.md); [heal](heal.md)`(h)` or `heal()` brings the host
back. The host must be of this network.

## Parameters

| Parameter | Description |
|---|---|
| `h` | the host |

## Return value

None.

## Complexity

Constant.

## Exceptions

- `std::logic_error` when `h` is empty (default-constructed).
- `std::invalid_argument` when `h` is of another network.

Nothing is changed then.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;
using namespace std::chrono_literals;

int main() {
    async::manual_clock clock;
    clock.install();
    net::simulated_network sim;
    sim.install();
    auto server = sim.add_host("server");
    net::listener l = server.run(net::tcp::async_listen(":7")).wait();
    sim.isolate(server);
    time_point start = clock.now();
    auto c = clock.run(net::tcp::async_connect("server:7", 2s));
    println("{} after {}", c.error().is_timeout(), duration(clock.now() - start).to_string());
}
```

Output:

```text
true after 2s
```

## See also

- [heal](heal.md): the host back
- [partition](partition.md): two hosts cut
- [sgcl::net::simulated_network](README.md)
