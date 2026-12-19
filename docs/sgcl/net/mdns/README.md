[sgcl](../../README.md) › [net](../README.md)

# sgcl::net::mdns

```cpp
#include <sgcl/net/mdns.h>   // or <sgcl/net.h>

namespace sgcl::net {
    struct mdns {
        struct options;
        class responder;
    };
}
```

`sgcl::net::mdns` is multicast DNS, RFC 6762: the names under `.local` answered by the hosts of the link themselves,
with no server. [lookup](lookup.md) asks the link for a host's addresses; a [responder](../mdns-responder/README.md)
answers for this host: its name, the addresses of each interface, and the services
[dns_sd](../dns_sd/README.md) publishes on it. It is a structure of static functions and the responder's handle, as
[dns](../dns/README.md) is, and a name under `.local` given to dns's own lookups goes here too. Go's standard
library has neither side; Apple's mDNSResponder and Avahi are system daemons a program talks to, where here the
program is the peer itself.

Both sides keep to the RFC: a query is multicast to `224.0.0.251` and `ff02::fb`, port 5353, on each interface chosen
(all that are up and can multicast by default), with a TTL of 255; a question asked again and again backs off from
one second to an hour, lists the answers its cache believes so that responders leave them out, and asks for a record
again before its TTL runs out; the cache keeps what comes, a goodbye or a cache-flush ending a record a second
later. A responder probes for its names before it announces them, renames one another host holds, answers at once
for what it alone owns and after a short random wait for what many share, multicasts a record on a link at most once
a second (§6), and says goodbye when it closes.

## Rules

- The sockets are bound to port 5353 with `SO_REUSEADDR` and `SO_REUSEPORT`, so the system's responder (macOS's
  mDNSResponder, Avahi on Linux) keeps its own socket there and both work; it is never asked to stop. On macOS,
  mDNSResponder answers on the loopback interface too, so a program that keeps to it sees the services the system
  publishes, and the system sees the program's.
- A query of [lookup](lookup.md), [dns_sd::resolve](../dns_sd/resolve.md) or [dns_sd::types](../dns_sd/types.md)
  waits for the first answer of a record a host owns uniquely (an address, an SRV) or for the timeout of
  [options](../mdns-options.md), 2 s by default, asked again a second and three seconds after the first; nobody's
  answer within it is `net::errc::host_not_found`.
- The engines under the lookups and browses of one set of interfaces are shared by the program, made at the first
  and closed after the last; a responder has sockets of its own.
- An engine, the lookups' or a responder's, starts whole or not at all: where its tasks cannot all be started (a
  process at its limit of threads), it is closed again, nothing of it kept, and the call that made it fails; the next
  call of those interfaces makes another. Only a task form awaited by a task on an
  [executor](../../async/executor/README.md) meets this, as an [io::error](../../io/error/README.md) of
  `std::errc::resource_unavailable_try_again`: [async_lookup](lookup.md), [async_resolve](../dns_sd/resolve.md),
  [async_types](../dns_sd/types.md), a responder's [async_start](../mdns-responder/start.md) and
  [async_publish](../dns_sd/publish.md) of dns_sd. A form for a thread runs its task on the scheduler: there the
  refused start is the `std::system_error` of [task::wait](../../async/task/wait.md), and the task, run later on a
  worker, starts its engine whole. A [browse](../dns_sd/browse.md), which throws nothing, does not fail so: its
  engine's tasks are queued for the workers' next start and it returns its browser
  ([async: The rules](../../async/README.md#the-rules), 5).
- A program sending multicast on a network interface may meet the system's local network permission (macOS 15); the
  loopback interface needs none.
- The interfaces are chosen as an engine starts: an interface that comes up later is not joined until the next one.
- What a host of the link says is believed only as far as the RFC lets it be: a response is taken only from port
  5353, from a source on one of the engine's links, and with an IP TTL of 255 where the system reports the TTL (§11:
  one that passed a router comes with less, whatever its source address says). A query with less sent to this
  host's unicast address is ignored (§5.5); one sent to the group is answered, by unicast to an address at most once
  a second where the system does not say where a query was sent, and a probe among them does not make a
  responder's name lose to it. The engine's own messages, unicast ones too, go out with 255.
- The cache is bounded. The engine of the lookups and browses keeps the records they ask for and, as the RFC has a
  querier do, what else it hears on the link: a responder multicasts a record at most once a second, so a resolve
  right after a browse finds what was announced a moment before. Of what no question asks it takes up to 1024
  records, then each new one in place of the oldest, never in place of a record a question asks for; the records of
  a lookup or a browse that ended give way like them, unless another question still asks for them. A responder's
  own sockets keep none of the link's traffic. At most 256 records of one name and type and 4096 in all, each
  believed for 75 minutes at most whatever its TTL says. A browser keeps at most 4096 events its reader has not
  taken; past them the newer ones are dropped. The cache keeps no share by sender: on a link any host may send with
  any source address, so a sender is no identity to hold to a share, and a record pushed out is asked for again on
  the link; what a question asks for is never given up for a record no question wants.
- A responder multicasts a record on a link at most once a second (§6), once in 250 ms in an answer to a probe: a
  query that asks again sooner is not answered by multicast, since every host of the link heard the answer. A
  question answered by unicast (QU from another host, a query from a port other than 5353) is answered all the same;
  a QU question of this machine is answered by multicast, so that every program at its port 5353 hears it, and the
  limit applies to it.
- The checks of mail ([spf](../spf/README.md), [dkim](../dkim/README.md), [dmarc](../dmarc/README.md),
  [arc](../arc/README.md), and the records of [mta_sts](../mta_sts/README.md) and [tls_rpt](../tls_rpt/README.md))
  never ask the link for the records they read: a record under `.local` is not found there. A TLS-RPT report to a
  destination under `.local` is sent as to any other address.

## Member types

| Type | Definition |
|---|---|
| [options](../mdns-options.md) | the interfaces and families, a lookup's wait, its QU question, a responder's host name |
| [responder](../mdns-responder/README.md) | a multicast DNS responder: this host's name, its addresses, the services published on it |

## Member functions

| Function | Description |
|---|---|
| [lookup, async_lookup](lookup.md) | the addresses of a host of the link (static) |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::mdns::options o;
    auto all = net::interfaces();
    for (auto& i : *all) {
        if (i.loopback) {
            o.interfaces.push_back(i);  // the loopback alone: nothing leaves the machine
        }
    }
    o.host = "docs-mdns";
    net::mdns::responder r = net::mdns::responder::start(o).value();
    println("{}", r.host_name());
    auto found = net::mdns::lookup("docs-mdns.local", o);
    println("{}", found->front());
    r.close();
}
```

Output:

```text
docs-mdns.local.
127.0.0.1
```

## See also

- [dns_sd](../dns_sd/README.md): the services of the link, browsed, resolved and published
- [dns](../dns/README.md): the lookups that send a name under `.local` here
- [udp::listen_multicast](../udp/listen_multicast.md): the sockets underneath
- `tests/net/mdns.cpp`: the querier against the responder on the loopback, probing and conflicts with two
  responders and a peer of the test's, goodbye, expiry, known answers, legacy unicast, dns-sd(1) both ways
