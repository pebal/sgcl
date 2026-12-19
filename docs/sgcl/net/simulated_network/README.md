[sgcl](../../README.md) › [net](../README.md)

# sgcl::net::simulated_network

```cpp
#include <sgcl/net/simulated_network.h>   // or <sgcl/net.h>

namespace sgcl::net {
    class simulated_network {
    public:
        struct link;
        struct options;
        struct statistics;
        class host;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::simulated_network` is a network in memory for tests, deterministic: hosts with names and addresses, and
between every two of them a path with its latency, jitter, bandwidth, and the loss, duplication and reordering of
datagrams, which [partitions](partition.md) cut and [heals](heal.md) restore. Once [installed](install.md), it is
where the module's calls go: [tcp::connect](../tcp/connect.md) and [tcp::listen](../tcp/listen.md),
[udp::bind](../udp/bind.md) and [udp::connect](../udp/connect.md), [dns::lookup](../dns/lookup.md), and everything
built on them — the [HTTP](../http/README.md) client and server, [TLS](../tls/README.md), WebSocket, MQTT, SMTP and
the rest — so the code under test runs as it is, with no type of the network in its signatures. A task runs on a
[host](../simulated_network-host/README.md) through [host::run](../simulated_network-host/run.md), and so does every task
it starts; the rest of the program, the test's own thread included, runs on the [main host](main_host.md).

Every delay is a point of the module's clock, so under an [async::manual_clock](../../async/manual_clock/README.md) a
minute of latencies and timeouts takes no real time ([manual_clock::run](../../async/manual_clock/run.md) moves the
time by itself), and every random draw is a hash of the seed and of what the sender has sent so far: the same test
gives the same arrivals, losses and timeouts on every run. Go's `testing/synctest` has the time alone; FoundationDB's
simulation and Rust's turmoil have the network, turmoil through types of its own that the code under test must use.

## Rules

- One network is installed at a time (asserted in debug builds). Like a manual clock, the object belongs to its
  scope: not copyable, not movable, and its destructor uninstalls it. The [hosts](../simulated_network-host/README.md)
  are handles of one word, which go into tasks by value.
- A host has one address, its loopback (`127.0.0.1`, `::1`) and its own TCP and UDP ports; its name and `localhost`
  are what a lookup finds, without case, a trailing dot ignored. A name no host has is `errc::host_not_found`, an
  address no host has `EHOSTUNREACH`.
- A connect takes the round trip of its path: the server's [accept](../listener/accept.md) gets the connection when
  the first packet arrives, the client's connect returns when the answer is back. No listener at the port is
  `ECONNREFUSED`; a full backlog (128) drops the SYN, which goes again from the same port 1, 3, 7... seconds after
  the first until `connect_timeout` (`ETIMEDOUT`), as a kernel's does. A client's port is the next ephemeral one
  that no live connection its host dialed holds. A listen of `":p"` takes every address of its host, one of
  `"127.0.0.1:p"` its loopback alone; a port taken is `EADDRINUSE`, unless both listeners take
  [reuse_port](../tcp/listen.md), and then they take the connections in turn.
- A stream is reliable and in order. A write over a path with a bandwidth or a jitter is cut into segments of at most
  16 KB; each leaves when the path's bandwidth has room, arrives a latency and a draw of the jitter later, never before
  the one in front of it, and waits while its direction holds the [buffer](../simulated_network-options.md) unread, as a
  socket's buffer does. Over a path without conditions (no latency, bandwidth or jitter) what a write puts is there
  at once. A path whose conditions were lifted ([set_link](set_link.md)) leaves the segments sent under them to arrive
  when they were to, in order, and what is written after them arrives behind them; once they have all arrived, what a
  write puts is there at once again. Deadlines, [close](../connection/close.md) from another task and
  [close_write](../connection/close_write.md) are as on a socket, and so is an
  [http::server](../http/server/README.md)'s `write_idle_timeout`, on the network's clock: a write waiting for room,
  or for the reset of a peer that closed, fails with `ETIMEDOUT` once it put no byte for the bound; room a read gave
  counts once the write takes it, and a link that delivers nothing (a cut, a latency past the bound) gives none. A write to a peer that closed goes out and comes to
  nothing, and brings back a reset a round trip later (across a cut, a round trip after both ways are open again):
  from then on writes are `EPIPE`. A close with bytes arrived and unread sends a reset in place of the end; bytes
  still on their way when it closes let the end through and bring the reset back after them. A read gives what
  arrived, then the end; once a reset has arrived, `ECONNRESET` once and then the end, as macOS's sockets do (a
  Linux socket that read the end keeps reading it).
  `set_no_delay` and `set_keep_alive` succeed and change nothing.
- A datagram is lost on a draw of the [link](../simulated_network-link.md)'s loss, across a cut, to a port no socket
  holds, or into a queue over the buffer; otherwise it arrives a latency, the bandwidth's time and a draw of the jitter
  after it was sent, once more on a draw of the duplication, `reorder_delay` later on a draw of the reordering. More
  than 65507 bytes is `EMSGSIZE`. A datagram to a group reaches every socket that joined it at the port, on every host,
  its sender's own unless [set_multicast_loopback](../udp-socket/set_multicast_loopback.md) turned that off.
- A cut affects what is sent from then on: a stream's bytes wait and leave at the heal, in order, a connect waits (for
  `connect_timeout`, then `ETIMEDOUT`), a datagram is lost; what was on its way arrives.
- A connected UDP socket that sends to its peer's port, which no socket of the host holds, hears of it a round trip
  later, as from ICMP's port unreachable: its next receive is `ECONNREFUSED`, once. A socket not connected hears
  nothing.
- Not simulated: unix-domain sockets, the reverse lookup and ICMP beyond that refusal; they are the system's as
  before.
- The same seed and the same program, over the same build of the library, give the same result. Under
  [sgcl::sim](../../sim/README.md) a read or a write also draws its [faults](../../core/fault.md) (`short_io`,
  `connection_reset`), and another version of the library may draw them at other points of a call, so the same seed
  gives another sequence of faults, as a [trace](../../sim/trace.md) replays only with the same build. Tasks that race
  to send on one path may take its bandwidth in another order on another run: that order is the program's, not the
  network's.

## How it works

The network's hosts, paths, connections and sockets lie under one lock of the network: a free lock is taken with one
compare-exchange, one that another thread holds is waited for with a short spin, then a park. A read or a write holds
it for one look at its connection and lets it go before it wakes anyone. A write copies its bytes into segments the
network keeps, each with the point it arrives at, and a read copies out of the segments that have arrived: every byte
is copied twice, where [connection::in_memory](../connection/in_memory.md), which has no conditions, copies once. The
clock is read only when a call needs it: a stream's read or write over a path without conditions (no latency,
bandwidth or jitter) and without a deadline reads none. After its conditions are lifted, each write reads it once
while a segment sent under them is still on its way, and none again once they have all arrived. A write that waits
under a server's idle bound reads it once at its wait; the direction's one timer of the bound is made at its first
wait and again at most once per bound, never once per wait, and keeps nothing of the connection alive.

A task's read takes what has arrived, and its write puts what the direction has room for, in that one look, with no
task of the transport's own; only a read or a write that must wait makes one. A wait is a small managed waiter on what
it waits for (the bytes of a direction, its room, a socket's datagrams), woken once, by what it waits for or by its
point, whichever comes first; it has a timer only when it has a point — the next arrival or a deadline — and the timer
keeps nothing of the wait alive. A wait given up, its point passed, stays on the list of what it waited for until the
list has doubled since it was last swept, so a list holds at most twice its live waits and a few more. A task woken by
a worker goes to that worker's next slot, to run there as soon as the waker suspends; one woken by another thread is
handed to a worker as the [scheduler](../../async/scheduler/README.md) hands such wakes; a woken thread is unparked.

## Member types

| Type | Definition |
|---|---|
| [link](../simulated_network-link.md) | the conditions of a path, one direction |
| [options](../simulated_network-options.md) | the seed, the default link, the buffer and the connect timeout |
| [statistics](../simulated_network-statistics.md) | the counts of what went through |
| [host](../simulated_network-host/README.md) | a host of the network, a handle |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](simulated_network.md) | a network with its main host, not yet installed |
| `(destructor)` | uninstalls the network when it is installed |

#### Installation

| Function | Description |
|---|---|
| [install](install.md) | makes the network where the module's TCP, UDP and lookups go |
| [uninstall](uninstall.md) | gives them back to the system |
| [installed](installed.md) | checks whether this network is installed |

#### Hosts

| Function | Description |
|---|---|
| [add_host](add_host.md) | a host with its name and address |
| [main_host](main_host.md) | the host of the code that runs on no other |

#### Paths

| Function | Description |
|---|---|
| [set_link](set_link.md) | the conditions between two hosts |
| [partition](partition.md) | cuts the paths between two hosts |
| [partition_one_way](partition_one_way.md) | cuts the path from one host to another |
| [isolate](isolate.md) | cuts a host from every other |
| [heal](heal.md) | undoes cuts: every one, two hosts', a host's |

#### Statistics

| Function | Description |
|---|---|
| [get_statistics](get_statistics.md) | the counts of what went through the network |

## Complexity

A read or a write is one hold of the network's lock and the copy of the bytes; a wait is one small waiter, and a
timer only when it has a point. Installed or not, the module's real sockets pay one load of a pointer where a socket
is made, nothing per read or write.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;
using namespace std::chrono_literals;

async::task<> echo(net::listener l) {
    auto c = co_await l.async_accept();
    auto line = co_await c->async_read_line();
    co_await c->async_write(**line + "\n");
}

async::task<string> ask() {
    auto c = co_await net::tcp::async_connect("server:7");
    co_await c->async_write("ping\n");
    auto line = co_await c->async_read_line();
    co_return **line;
}

int main() {
    async::manual_clock clock;
    clock.install();
    net::simulated_network sim;
    sim.install();
    auto server = sim.add_host("server");
    sim.set_link(sim.main_host(), server, {.latency = 50ms});

    net::listener l = server.run(net::tcp::async_listen(":7")).wait();
    auto serving = async::spawn(server.run(echo(l)));
    time_point start = clock.now();
    string reply = clock.run(ask());
    println("{} after {}", reply, duration(clock.now() - start).to_string());
}
```

Output:

```text
ping after 200ms
```

## See also

- [simulated_network::host](../simulated_network-host/README.md): a host, and the tasks that run on it
- [async::manual_clock](../../async/manual_clock/README.md): the time of a test, and its [run](../../async/manual_clock/run.md)
- [connection::in_memory](../connection/in_memory.md): two ends in memory, without a network
- [tcp](../tcp/README.md), [udp](../udp/README.md), [dns](../dns/README.md): what goes to the network once it is installed
- [The module](../README.md)
