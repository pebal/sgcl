[sgcl](../../README.md) › [net](../README.md) › [dns](../dns/README.md) › [blocklist](README.md)

# sgcl::net::dns::blocklist::contains

```cpp
bool contains(string_view name) const noexcept;
```

Whether the name is blocked: an entry matches it and no exception does. The name's final dot is optional, its case is not compared.

## Parameters

| Parameter | Description |
|---|---|
| `name` | the name |

## Return value

`true` when the name is blocked; `false` too for a text that is no name.

## Complexity

Linear in the name's labels: one probe each.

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
    println("{} {}", b.contains("ADS.example.com"), b.contains("sub.ads.example.com."));
}
```

Output:

```text
true false
```

## See also

- [match](match.md)
- [sgcl::net::dns::blocklist](README.md)
