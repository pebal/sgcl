[sgcl](../README.md) › [net](README.md) › [dns](dns/README.md) › [name_server](dns-name_server/README.md) › secondary_options

# sgcl::net::dns::name_server::secondary_options

```cpp
#include <sgcl/net/dns_server.h>

namespace sgcl::net {
    struct dns {
        class name_server {
        public:
            struct secondary_options {
                vector<dns::server> primaries;
                string file;
                net::ip_set clients;
                vector<dns::server> notify;
                bool catalog = false;
                optional<dns::tsig_key> key;
            };
        };
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::dns::name_server::secondary_options` is what a secondary zone is made with, the second argument of
[put_secondary](dns-name_server/put_secondary.md).

## Member objects

| Member | Description |
|---|---|
| `primaries` | the primaries, asked in order: an address (`"192.0.2.1"`, port 53) asked over TCP for transfers and UDP for its serial; `"tcp://…"` over TCP alone; `"tls://…"` over TLS (XoT, RFC 9103), its certificate checked for `name` or pinned ([dns::server](dns-server.md)); one at least |
| `file` | the zone kept here between runs: read at the start, written after each transfer; empty by default: memory only |
| `clients` | the clients of its view, as [zone_options](dns-name_server-zone_options.md)'s; empty by default: everyone |
| `notify` | further secondaries told of a new serial, each of which may transfer the zone, as [zone_options](dns-name_server-zone_options.md)'s; empty by default: none but the server's `transfer_clients` |
| `catalog` | the zone is a catalog (RFC 9432, schema version 2): its members become secondaries of the same primaries, those it drops are erased; false by default |
| `key` | a [TSIG key](dns-tsig_key/README.md) shared with the primaries: the transfers in and the SOA checks signed with it, every message of their answers verified (up to 99 unsigned ones between two signed, RFC 8945 §5.3.1, the first and the last signed), the primaries' NOTIFY required signed by it; none by default. An empty handle (a default-constructed key) is [put_secondary](dns-name_server/put_secondary.md)'s error `EINVAL`, nothing sent, never an unsigned transfer |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/dns_server.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::dns::name_server ns;
    auto r = ns.put_secondary("example.test.", {.primaries = {"127.0.0.1:1"}, .file = "example.test.zone"});
    println("{} {}", r.has_value(), ns.zones().size());  // no primary answers: the zone waits for one
    ns.close();
}
```

Output:

```text
false 0
```

## See also

- [put_secondary](dns-name_server/put_secondary.md)
- [name_server](dns-name_server/README.md)
