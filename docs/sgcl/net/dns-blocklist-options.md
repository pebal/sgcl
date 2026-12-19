[sgcl](../README.md) › [net](README.md) › [dns](dns/README.md) › [blocklist](dns-blocklist/README.md) › options

# sgcl::net::dns::blocklist::options

```cpp
#include <sgcl/net/dns_server.h>

namespace sgcl::net {
    struct dns {
        class blocklist {
        public:
            struct options {
                action blocked = action::null_address;
                uint32_t ttl = 10;
            };
        };
    };
}
```

How a [blocklist](dns-blocklist/README.md) made by [parse](dns-blocklist/parse.md), [load](dns-blocklist/load.md) or
its [constructor](dns-blocklist/dns-blocklist.md) answers.

## Member objects

| Member | Description |
|---|---|
| `blocked` | the [action](dns-blocklist-action.md); `null_address` by default |
| `ttl` | the TTL of a blocked answer, seconds; 10 by default |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/dns_server.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    auto b = net::dns::blocklist::parse("ads.example.com\n", {.blocked = net::dns::blocklist::action::refused, .ttl = 60});
    println("{}", b.contains("ads.example.com."));
}
```

Output:

```text
true
```

## See also

- [action](dns-blocklist-action.md)
- [blocklist](dns-blocklist/README.md)
