[sgcl](../README.md) › [net](README.md) › [dns](dns/README.md) › [blocklist](dns-blocklist/README.md) › action

# sgcl::net::dns::blocklist::action

```cpp
#include <sgcl/net/dns_server.h>

namespace sgcl::net {
    struct dns {
        class blocklist {
        public:
            enum class action : uint8_t {
                null_address,
                nxdomain,
                refused
            };
        };
    };
}
```

How a [blocklist](dns-blocklist/README.md) answers a name it blocks; each answer carries EDE 15 Blocked (RFC 8914)
with the entry's line.

| Value | Description |
|---|---|
| `null_address` | 0.0.0.0 for A, `::` for AAAA, NODATA for the other types: the default, Pi-hole's (clients then try neither other resolvers nor search domains) |
| `nxdomain` | no such name |
| `refused` | REFUSED |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/dns_server.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::dns::name_server ns;
    ns.set_blocklist(net::dns::blocklist::parse("ads.example.com\n", {.blocked = net::dns::blocklist::action::nxdomain}));
    net::udp::socket u = net::udp::bind("127.0.0.1:0");
    async::go(ns.async_serve(u));
    net::dns::options o = {.servers = {u.local_endpoint().to_string()}};
    println("{}", net::dns::lookup("ads.example.com.", o).error().message());
    ns.close();
}
```

Output:

```text
lookup ads.example.com.: no such host
```

## See also

- [options](dns-blocklist-options.md)
- [blocklist](dns-blocklist/README.md)
