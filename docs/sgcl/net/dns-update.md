[sgcl](../README.md) › [net](README.md) › [dns](dns/README.md) › update

# sgcl::net::dns::update

```cpp
#include <sgcl/net/dns.h>   // or <sgcl/net.h>

namespace sgcl::net {
    struct dns {
        struct update {
            string zone;
            vector<record> rrsets_exist;
            vector<string> names_in_use;
            vector<record> rrsets_not_exist;
            vector<string> names_not_in_use;
            vector<record> remove;
            vector<record> add;
        };
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::dns::update` is a dynamic update (RFC 2136 §2) for [send_update](dns/send_update.md): the zone, the
prerequisites that must hold, and the changes, which the server applies all or none. The order of the fields is the
message's; a designated initializer names those it uses. A [record](dns-record/README.md) with empty data means the
RRset of its name and type (class ANY on the wire), one with data that record (class NONE in a removal); the TTL of
a removal or a prerequisite is not looked at.

## Member objects

| Member | Description |
|---|---|
| `zone` | the zone's name; empty by default: the zone of the first name, found by its SOA |
| `rrsets_exist` | §2.4.1, data empty: an RRset of the name and type exists; §2.4.2, with data: the RRset is exactly these records |
| `names_in_use` | §2.4.4: the name has some record |
| `rrsets_not_exist` | §2.4.3: no RRset of the name and type (data ignored) |
| `names_not_in_use` | §2.4.5: the name has no record |
| `remove` | §2.5.2–2.5.4: data empty, the RRset of the type (type `any`: every RRset of the name); with data, that record |
| `add` | §2.5.1: added to their RRsets, with the TTL given |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/dns_server.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::dns::name_server ns;
    ns.update_clients = net::ip_set("127.0.0.1");
    ns.put_zone(net::dns::zone::parse(R"(
$ORIGIN example.test.
$TTL 300
@     SOA   ns1 hostmaster 1 3600 600 86400 300
      NS    ns1
      MX    10 mail
ns1   A     127.0.0.1
www   A     192.0.2.10
)").value());
    net::udp::socket u = net::udp::bind("127.0.0.1:0");
    async::go(ns.async_serve(u));
    net::dns::options o = {.servers = {u.local_endpoint().to_string()}};
    net::dns::record old = {"www.example.test.", net::dns::type::a, 0, "192.0.2.10"};
    net::dns::record rrset = {"www.example.test.", net::dns::type::a, 0, ""};
    net::dns::record fresh = {"www.example.test.", net::dns::type::a, 300, "192.0.2.30"};
    net::dns::update move = {.zone = "example.test.", .rrsets_exist = {old}, .remove = {rrset},
                             .add = {fresh}};
    net::dns::send_update(move, {.server = u.local_endpoint().to_string()}).value();
    println("{}", net::dns::lookup("www.example.test.", o).value()[0]);
    ns.close();
}
```

Output:

```text
192.0.2.30
```

## See also

- [send_update, async_send_update](dns/send_update.md)
- [update_options](dns-update_options.md)
