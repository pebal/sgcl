[sgcl](../../README.md) › [net](../README.md) › [simulated_network](README.md)

# sgcl::net::simulated_network::set_link

```cpp
void set_link(const host& a, const host& b, const link& l);                             // (1)
void set_link(const host& a, const host& b, const link& a_to_b, const link& b_to_a);    // (2)
```

Sets the conditions of the paths between two hosts: their latency, jitter and bandwidth, and the loss, duplication
and reordering of their datagrams ([link](../simulated_network-link.md)).

1. Both ways the same.
2. Each way its own: `a_to_b` for what `a` sends to `b`, `b_to_a` for the answer.

A path's bandwidth is shared by everything on it, every connection and socket from the one host to the other. A
change applies to what is sent from then on; what is on its way arrives as it was sent. A connection's bytes written
after conditions are lifted arrive behind those still on their way, in order, and at once from the moment they have
all arrived. A host with itself is its loopback, without delay until `set_link(h, h, l)` gives it one. Both hosts
must be of this network.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the two hosts |
| `l` | the conditions both ways |
| `a_to_b`, `b_to_a` | the conditions of each way |

## Return value

None.

## Complexity

Constant.

## Exceptions

- `std::logic_error` when a host is empty (default-constructed).
- `std::invalid_argument` when a host is of another network.

Nothing is changed then.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;
using namespace std::chrono_literals;

async::task<> count(net::listener l) {
    auto c = co_await l.async_accept();
    auto all = co_await c->async_read_all();
    co_await c->async_write(to_string(all->size()) + "\n");
}

async::task<string> upload() {
    auto c = co_await net::tcp::async_connect("store:9");
    time_point start = sgcl::clock::now();
    vector<byte> data(1000000);
    co_await c->async_write(data);
    c->close_write();
    auto line = co_await c->async_read_line();
    co_return **line + " bytes in " + duration(sgcl::clock::now() - start).to_string();
}

int main() {
    async::manual_clock clock;
    clock.install();
    net::simulated_network sim;
    sim.install();
    auto store = sim.add_host("store");
    // a megabyte a second up, a fast answer back
    sim.set_link(sim.main_host(), store, {.latency = 10ms, .bandwidth = 1000000},
                 {.latency = 10ms});
    net::listener l = store.run(net::tcp::async_listen(":9")).wait();
    auto serving = async::spawn(store.run(count(l)));
    println("{}", clock.run(upload()));
}
```

Output:

```text
1000000 bytes in 1.02s
```

## See also

- [link](../simulated_network-link.md): the conditions
- [partition](partition.md): a path cut
- [sgcl::net::simulated_network](README.md)
