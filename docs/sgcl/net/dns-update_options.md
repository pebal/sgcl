[sgcl](../README.md) › [net](README.md) › [dns](dns/README.md) › update_options

# sgcl::net::dns::update_options

```cpp
#include <sgcl/net/dns.h>   // or <sgcl/net.h>

namespace sgcl::net {
    struct dns {
        struct update_options {
            dns::server server;
            optional<dns::tsig_key> key;
            duration timeout = 10 * second;
            dns::options dns;
        };
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::dns::update_options` is where and how [send_update](dns/send_update.md) sends an update.

## Member objects

| Member | Description |
|---|---|
| `server` | the primary ([dns::server](dns-server.md)): an address over UDP (TCP for a long update), `tcp://`, `tls://`; empty by default: the MNAME of the zone's SOA (RFC 2136 §4) |
| `key` | the update signed with it, the answer's TSIG required and verified ([tsig_key](dns-tsig_key/README.md)); none by default: unsigned. An empty handle (a default-constructed key) is refused by [send_update](dns/send_update.md) with `std::invalid_argument` at the call |
| `timeout` | the whole exchange, the lookups of the SOA and the primary included; 10 s by default |
| `dns` | the resolver of the SOA and of the primary's name ([dns::options](dns-options.md)); `/etc/resolv.conf`'s by default |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;
using namespace std::chrono_literals;

int main() {
    net::udp::socket silent = net::udp::bind("127.0.0.1:0");  // a primary that never answers
    net::dns::update_options to = {.server = silent.local_endpoint().to_string(), .timeout = 100ms};
    net::dns::record x = {"x.example.test.", net::dns::type::a, 300, "192.0.2.1"};
    auto r = net::dns::send_update({.zone = "example.test.", .add = {x}}, to);
    println("{}", r.error().is_timeout());
}
```

Output:

```text
true
```

## See also

- [send_update, async_send_update](dns/send_update.md)
- [update](dns-update.md)
