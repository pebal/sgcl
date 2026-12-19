[sgcl](../README.md) › [net](README.md) › [dns](dns/README.md) › [zone](dns-zone/README.md) › options

# sgcl::net::dns::zone::options

```cpp
#include <sgcl/net/dns_server.h>

namespace sgcl::net {
    struct dns {
        class zone {
        public:
            struct options {
                size_t max_generated = 65536;
            };
        };
    };
}
```

How a master file is read by [parse](dns-zone/parse.md), [load](dns-zone/load.md) and `async_load`.

## Member objects

| Member | Description |
|---|---|
| `max_generated` | the records `$GENERATE` may make in a file and its `$INCLUDE`s together and the names they make: each record counts one, and each name above its owner that neither the line's previous record nor the origin has counts one more (`a.b.c.x$` makes three a record, `x$.a.b.c` three for its line's first record alone); past it the zone is refused with `net::errc::malformed_zone`; 65536 by default (BIND's limit) |

A line of 30 bytes may make all of them; at the peak of a zone's build a record costs some 200 B and a name above
its owner 40 B, about 13 MB at the default; a program reading a text it did not write sets fewer.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/dns_server.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    string text = "$ORIGIN g.test.\n@ SOA ns h 1 2 3 4 5\n$GENERATE 1-500 h$ A 192.0.2.1\n";
    println("{}", net::dns::zone::parse(text)->size());
    auto small = net::dns::zone::parse(text, "", {.max_generated = 100});
    println("{}", small.error().message());
}
```

Output:

```text
501
parse zone line 3: $GENERATE's range is start-stop[/step], at most 100 records: malformed DNS zone
```

## See also

- [parse](dns-zone/parse.md)
- [load](dns-zone/load.md)
- [sgcl::net::dns::zone](dns-zone/README.md)
