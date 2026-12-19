[sgcl](../README.md) › [net](README.md) › [dns](dns/README.md) › [name_server](dns-name_server/README.md) › statistics

# sgcl::net::dns::name_server::statistics

```cpp
#include <sgcl/net/dns_server.h>

namespace sgcl::net {
    struct dns {
        class name_server {
        public:
            struct statistics {
                uint64_t queries = 0;
                uint64_t udp = 0;
                uint64_t tcp = 0;
                uint64_t tls = 0;
                uint64_t https = 0;
                uint64_t authoritative = 0;
                uint64_t cache_hits = 0;
                uint64_t forwarded = 0;
                uint64_t stale = 0;
                uint64_t blocked = 0;
                uint64_t denied = 0;
                uint64_t replaced = 0;
                uint64_t refused = 0;
                uint64_t failed = 0;
                uint64_t malformed = 0;
                uint64_t rate_limited = 0;
                uint64_t transfers = 0;
                size_t cache_entries = 0;
            };
        };
    };
}
```

`sgcl::net::dns::name_server::statistics` is what a [name_server](dns-name_server/README.md) has done since it was
made, as [stats](dns-name_server/stats.md) gives it.

## Member objects

| Member | Description |
|---|---|
| `queries` | every query read, whatever came of it |
| `udp`, `tcp`, `tls`, `https` | the queries by face |
| `authoritative` | answered from a zone, referrals and local zones included |
| `cache_hits` | answered from the cache |
| `forwarded` | questions sent upstream (or resolved from the root) |
| `stale` | answered past their TTL (RFC 8767) |
| `blocked` | answered by the blocklist or a policy zone |
| `denied`, `replaced` | answered by a hook's deny, by a hook's replace |
| `refused`, `failed` | answered REFUSED, SERVFAIL, for any reason |
| `malformed` | FORMERR, or dropped unread |
| `rate_limited` | dropped or truncated by `rate_limit` |
| `transfers` | AXFR and IXFR served |
| `cache_entries` | the answers the cache holds now |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/dns_server.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::dns::name_server ns;
    auto s = ns.stats();
    println("{} {}", s.queries, s.cache_entries);
}
```

Output:

```text
0 0
```

## See also

- [stats](dns-name_server/stats.md)
- [name_server](dns-name_server/README.md)
