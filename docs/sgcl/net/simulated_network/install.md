[sgcl](../../README.md) › [net](../README.md) › [simulated_network](README.md)

# sgcl::net::simulated_network::install

```cpp
void install() noexcept;
```

Makes this network where the module's TCP, UDP and lookups go: from the call on, [tcp::connect](../tcp/connect.md),
[tcp::listen](../tcp/listen.md), [udp::bind](../udp/bind.md), [udp::connect](../udp/connect.md),
[udp::listen_multicast](../udp/listen_multicast.md) and [dns::lookup](../dns/lookup.md), in both forms, are this
network's, and so is everything built on them: the [HTTP](../http/README.md) client and server, [TLS](../tls/README.md),
WebSocket, MQTT and the module's other protocols. The code under test is not changed, nor told: a listen of `":8080"`
takes the port of its [host](../simulated_network-host/README.md), a connect to `"db:5432"` finds the host named `db`.
Connections and sockets made before the call stay the system's.

Installing a network that is installed already does nothing; installing a second one while another is, is a contract
violation (asserted in debug builds).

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
    net::listener l = net::tcp::listen(":0");  // the main host's first free port
    println("{}", l.local_endpoint());
    auto c = net::tcp::connect(l.local_endpoint());
    println("{} -> {}", c->local_endpoint(), c->remote_endpoint());
}
```

Output:

```text
[::]:49152
[::1]:49153 -> [::1]:49152
```

## See also

- [uninstall](uninstall.md): the system's network again
- [installed](installed.md): whether this network is the one
- [sgcl::net::simulated_network](README.md)
