[sgcl](../../README.md) › [net](../README.md) › [dns](../dns/README.md) › [name_server](README.md)

# sgcl::net::dns::name_server::set_blocklist

```cpp
void set_blocklist(const dns::blocklist& b) const;
```

Puts the blocklist in use from the next query; the queries in flight finish with the old one. A blocked name is
answered as the list's action says (0.0.0.0 and ::, NXDOMAIN, REFUSED), with EDE 15 and the entry as its text. An
empty list blocks nothing.

## Parameters

| Parameter | Description |
|---|---|
| `b` | the list ([blocklist](../dns-blocklist/README.md)) |

## Return value

None.

## Complexity

Constant.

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
    ns.set_blocklist(net::dns::blocklist::parse("||ads.example.test^\n"));
    net::udp::socket u = net::udp::bind("127.0.0.1:0");
    async::go(ns.async_serve(u));
    net::dns::options o = {.servers = {u.local_endpoint().to_string()}};
    println("{}", net::dns::lookup("tracker.ads.example.test.", o).value()[0]);
    ns.close();
}
```

Output:

```text
0.0.0.0
```

## See also

- [blocklist](../dns-blocklist/README.md)
- [sgcl::net::dns::name_server](README.md)
