[sgcl](../../README.md) › [net](../README.md) › [dns](../dns/README.md) › [name_server](README.md)

# sgcl::net::dns::name_server::stats

```cpp
statistics stats() const noexcept;
```

The server's counters since it was made ([statistics](../dns-name_server-statistics.md)): each a sum of
counters per thread, read at no single moment while queries go on.

## Parameters

None.

## Return value

The counters.

## Complexity

Linear in the threads that counted.

## Exceptions

None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/dns_server.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::dns::name_server ns;
    ns.put_zone(net::dns::zone("example.test.", {
        {.name = "www", .type = net::dns::type::a, .ttl = 300, .data = "192.0.2.10"},
    }));
    net::udp::socket u = net::udp::bind("127.0.0.1:0");
    async::go(ns.async_serve(u));
    net::dns::options o = {.servers = {u.local_endpoint().to_string()}};
    net::dns::lookup("www.example.test.", o);
    auto s = ns.stats();
    println("{} queries, {} over UDP, {} authoritative", s.queries, s.udp, s.authoritative);
    ns.close();
}
```

Output:

```text
2 queries, 2 over UDP, 2 authoritative
```

## See also

- [statistics](../dns-name_server-statistics.md)
- [sgcl::net::dns::name_server](README.md)
