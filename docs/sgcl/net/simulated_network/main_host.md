[sgcl](../../README.md) › [net](../README.md) › [simulated_network](README.md)

# sgcl::net::simulated_network::main_host

```cpp
host main_host() const noexcept;
```

Returns the host the network was made with, `"main"` at `10.0.0.1`: the host of the code that runs on no other. The
test's own thread, what it calls in the blocking forms, and a task started outside every
[host::run](../simulated_network-host/run.md) connect, listen and bind on it. A task may run on it explicitly as on
any host, `sim.main_host().run(t)`.

## Parameters

None.

## Return value

The main host.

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
    net::simulated_network sim;
    sim.install();
    auto web = sim.add_host("web");
    net::listener l = web.run(net::tcp::async_listen(":80")).wait();
    auto c = net::tcp::connect("web:80");  // from the test's thread: the main host
    auto s = l.accept();
    println("{} -> {}", c->local_endpoint(), c->remote_endpoint());
    println("{} sees {}", sim.main_host().name(), s->remote_endpoint().address());
}
```

Output:

```text
10.0.0.1:49152 -> 10.0.0.2:80
main sees 10.0.0.1
```

## See also

- [add_host](add_host.md): the other hosts
- [host::run](../simulated_network-host/run.md): a task on a host
- [sgcl::net::simulated_network](README.md)
