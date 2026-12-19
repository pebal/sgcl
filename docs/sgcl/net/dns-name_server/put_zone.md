[sgcl](../../README.md) › [net](../README.md) › [dns](../dns/README.md) › [name_server](README.md)

# sgcl::net::dns::name_server::put_zone

```cpp
void put_zone(const dns::zone& z) const;                           // (1)
void put_zone(const dns::zone& z, const zone_options& o) const;    // (2)
```

Answers from the zone from the next query on, in place of the zone of its origin (and clients) the server had, a
query in flight answered from the old version or the new whole. A zone that takes the place of an older version of
a lower serial has its diff kept for IXFR (the last 64, or fewer whose records weigh less than the zone); each server
of the notify list is told of it (NOTIFY, RFC 1996, retried at 2, 4, 8, 16, 32 s) and may transfer it. A secondary of
the origin and clients is replaced (its timers stopped).

1. For every client.
2. With the clients of a view (`o.clients`: several zones of one origin, each answered to its clients; a query takes
   the first whose clients hold its client, else the one for everyone, else a shorter origin) and the notify list.

## Parameters

| Parameter | Description |
|---|---|
| `z` | the zone |
| `o` | the clients and the notify list ([zone_options](../dns-name_server-zone_options.md)) |

## Return value

None.

## Complexity

Linear in the server's origins (the set copied), and in the zone for its diff.

## Exceptions

- `std::invalid_argument` ("sgcl::net::dns::name_server::put_zone: an empty zone") when `z` is an empty handle (a
  default-constructed [zone](../dns-zone/README.md)); nothing is changed.
- `std::system_error` when the wake of a waiting task must start the scheduler's workers and a thread cannot be
  started ([async: The rules](../../async/README.md#the-rules), 5): it comes after the zone is published, a secondary
  of its origin and clients stopped and every NOTIFY of the notify list started, each woken task queued for the
  workers' next start.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/dns_server.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::dns::name_server ns;
    ns.put_zone(net::dns::zone("example.test.", {{.name = "git", .data = "10.0.3.4"}}),
                {.clients = net::ip_set("127.0.0.0/8, 10.0.0.0/8")});
    ns.put_zone(net::dns::zone("example.test.", {{.name = "git", .data = "203.0.113.4"}}));
    net::udp::socket u = net::udp::bind("127.0.0.1:0");
    async::go(ns.async_serve(u));
    net::dns::options o = {.servers = {u.local_endpoint().to_string()}};
    println("{}", net::dns::lookup("git.example.test.", o).value()[0]);  // the loopback's view
    ns.close();
}
```

Output:

```text
10.0.3.4
```

## See also

- [zone](../dns-zone/README.md)
- [put_secondary](put_secondary.md): a zone of a primary's
- [erase_zone](erase_zone.md)
- [sgcl::net::dns::name_server](README.md)
