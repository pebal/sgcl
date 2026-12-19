[sgcl](../../README.md) › [net](../README.md) › [simulated_network](../simulated_network/README.md) › host

# sgcl::net::simulated_network::host

```cpp
#include <sgcl/net/simulated_network.h>   // or <sgcl/net.h>

namespace sgcl::net {
    class simulated_network {
    public:
        class host;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::simulated_network::host` is a host of a [simulated network](../simulated_network/README.md): a name, an
address, a loopback and ports of its own, made by [add_host](../simulated_network/add_host.md) or the network's
[main host](../simulated_network/main_host.md). Code runs on it through [run](run.md): the connects, listens, binds and
lookups of a task given to `run` are the host's, and so are those of every task that task starts — a server's
connections, a client's pool, a retry's next attempt — with no change to the code. What runs on no host runs on the
main host.

A host is a handle of one word, a `tracked_ptr` to its state: a copy is the same host, and a task takes it by value.

## Rules

- A host made by the default constructor holds none (`!h`), nor does a copy of one: `operator bool` and `==` work on
  it, and every other operation throws `std::logic_error` at the call.
- A task started by a task on a host is on that host: spawned, awaited, given to `go`, started by a listener's accept
  loop or by a server for its connections. A task started from elsewhere (the test's thread, a task of another host)
  is on its starter's host, not on the host of the objects it uses.
- A connection, a listener and a socket keep the host they were made on, whoever uses them afterwards.
- A host belongs to its network: given to another network's [set_link](../simulated_network/set_link.md),
  [partition](../simulated_network/partition.md), [partition_one_way](../simulated_network/partition_one_way.md),
  [isolate](../simulated_network/isolate.md) or [heal](../simulated_network/heal.md), it throws
  `std::invalid_argument` at the call and nothing changes, an empty one `std::logic_error`; its `run` under another
  network installed is the main host's.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](simulated_network-host.md) | a handle that holds no host; a copy |
| [run](run.md) | a task run on the host |

#### Failures

| Function | Description |
|---|---|
| [crash](crash.md) | the host taken down: a process's end or a power loss |
| [restart](restart.md) | up again after a power loss, with no sockets |
| [is_up](is_up.md) | whether the host is up |

#### Observers

| Function | Description |
|---|---|
| [name](name.md) | the host's name |
| [address](address.md) | the host's address |
| [operator bool](operator_bool.md) | whether the handle holds a host |

## Non-member functions

| Function | Description |
|---|---|
| [operator==, operator!=](operator_cmp.md) | whether two handles are the same host |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;

async::task<string> whoami() {
    auto l = net::tcp::listen(":0");
    auto c = co_await net::tcp::async_connect(l->local_endpoint());
    co_return c->local_endpoint().to_string();
}

int main() {
    net::simulated_network sim;
    sim.install();
    auto a = sim.add_host("a");
    auto b = sim.add_host("b", net::ip_address("fd00::b"));
    println("{} {}", a.name(), a.run(whoami()).wait());
    println("{} {}", b.name(), b.run(whoami()).wait());
}
```

Output:

```text
a [::1]:49153
b [::1]:49153
```

## See also

- [add_host](../simulated_network/add_host.md): a host made
- [sgcl::net::simulated_network](../simulated_network/README.md)
