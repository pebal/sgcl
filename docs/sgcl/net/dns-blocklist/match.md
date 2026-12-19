[sgcl](../../README.md) › [net](../README.md) › [dns](../dns/README.md) › [blocklist](README.md)

# sgcl::net::dns::blocklist::match

```cpp
optional<string> match(string_view name) const;
```

The entry that blocks the name, as its line was written, whole whatever its length (a hosts line of many names
whole); none when the name is not blocked. The server's EDE carries the same line, its first 200 bytes at most, cut
before a character that does not fit whole ([blocklist](README.md#rules)).

## Parameters

| Parameter | Description |
|---|---|
| `name` | the name |

## Return value

The entry's line, or none.

## Complexity

Linear in the name's labels, and in the line copied.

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
    auto b = net::dns::blocklist::parse(R"(
0.0.0.0 ads.example.com
||tracker.example.net^
@@||ok.tracker.example.net^
)");
    println("{}", *b.match("cdn.tracker.example.net."));
    println("{}", b.match("ok.tracker.example.net.").has_value());
}
```

Output:

```text
||tracker.example.net^
false
```

A hosts line of 5000 names, kept once and given whole:

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/dns_server.h>
#include <sgcl/net.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    vector<string> parts = {"0.0.0.0"};
    for (int i : range(5000)) {
        parts.push_back(txt::format("host{}.ads.example", i));
    }
    string line = string::join(parts, ' ');
    auto b = net::dns::blocklist::parse(line);
    println("{} {} {}", b.size(), line.size(), b.match("host4999.ads.example.")->size());
}
```

Output:

```text
5000 103897 103897
```

## See also

- [contains](contains.md)
- [sgcl::net::dns::blocklist](README.md)
