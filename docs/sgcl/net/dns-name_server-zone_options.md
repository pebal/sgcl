[sgcl](../README.md) › [net](README.md) › [dns](dns/README.md) › [name_server](dns-name_server/README.md) › zone_options

# sgcl::net::dns::name_server::zone_options

```cpp
#include <sgcl/net/dns_server.h>

namespace sgcl::net {
    struct dns {
        class name_server {
        public:
            struct zone_options {
                net::ip_set clients;
                vector<dns::server> notify;
            };
        };
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::dns::name_server::zone_options` is a zone's place in a [name_server](dns-name_server/README.md), the
second argument of [put_zone](dns-name_server/put_zone.md): the clients of its view (split horizon) and the
secondaries told of its new serials. With both empty, the defaults, the zone is answered to every client and
transferred to none but the server's `transfer_clients`; a set `clients` answers it to those networks alone, and each
address of `notify` may also transfer it ([who is served](dns-name_server/README.md#rules)).

## Member objects

| Member | Description |
|---|---|
| `clients` | the clients this version of the origin is answered to ([ip_set](ip_set/README.md)); empty by default: every client |
| `notify` | the secondaries told of each new serial (NOTIFY, RFC 1996), each of which may transfer the zone; empty by default |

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
                {.clients = net::ip_set("10.0.0.0/8"), .notify = {"10.0.0.53"}});
    println("{}", ns.zones().size());
}
```

Output:

```text
1
```

## See also

- [put_zone](dns-name_server/put_zone.md)
- [name_server](dns-name_server/README.md)
