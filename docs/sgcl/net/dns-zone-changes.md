[sgcl](../README.md) › [net](README.md) › [dns](dns/README.md) › [zone](dns-zone/README.md) › changes

# sgcl::net::dns::zone::changes

```cpp
#include <sgcl/net/dns_server.h>

namespace sgcl::net {
    struct dns {
        class zone {
        public:
            struct changes {
                vector<record> remove;
                vector<record> add;
                uint32_t serial = 0;
            };
        };
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::dns::zone::changes` is what [apply](dns-zone/apply.md) changes in a zone: in the order of RFC 1995's
diffs, the records taken out, then the records put in, then the serial. Written with the names of its fields: both
lists are of records, so a change given without names would take its removals for its additions silently.

## Member objects

| Member | Description |
|---|---|
| `remove` | the records taken out, each one exact (name, type, data; the TTL not compared); empty by default |
| `add` | the records put in; an SOA among them replaces the zone's; empty by default |
| `serial` | the new serial; 0, the default: the current one plus one |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/dns_server.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::dns::zone z("x.test.", {{.name = "a", .data = "192.0.2.1"}});
    auto next = z.apply({.add = {{.name = "b", .data = "192.0.2.2"}}, .serial = 2026100900});
    println("{} {}", next->serial(), next->size());
}
```

Output:

```text
2026100900 3
```

## See also

- [apply](dns-zone/apply.md)
- [zone](dns-zone/README.md)
