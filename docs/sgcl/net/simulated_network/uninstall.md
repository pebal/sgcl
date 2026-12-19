[sgcl](../../README.md) › [net](../README.md) › [simulated_network](README.md)

# sgcl::net::simulated_network::uninstall

```cpp
void uninstall() noexcept;
```

Gives the module's TCP, UDP and lookups back to the system: what is made from the call on is a real socket again. The
connections, listeners and sockets the network made stay its own and go on working, with their delays, until they
are closed. A network not installed is left as it is; the destructor calls this.

## Parameters

None.

## Return value

None.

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
    net::listener l = net::tcp::listen(":7");
    auto c = net::tcp::connect("localhost:7");
    auto s = l.accept();
    sim.uninstall();
    println("{}", sim.installed());
    c->write("still there\n");
    println("{}", s->read_line()->value());
}
```

Output:

```text
false
still there
```

## See also

- [install](install.md): the network in use
- [sgcl::net::simulated_network](README.md)
