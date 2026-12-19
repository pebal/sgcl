[sgcl](../../README.md) › [net](../README.md) › [dns](../dns/README.md) › [blocklist](README.md)

# sgcl::net::dns::blocklist::parse

```cpp
static blocklist parse(string_view text, const options& o = {});
```

A list of a text, its lines in any of the list's [forms](README.md#rules), mixed. Never fails: a line of no form
is skipped and counted in [invalid](invalid.md), since the public lists carry syntax a DNS server has no use for.
A line is kept once, whole, by its first entry, however many names it has; one the list cannot hold (past the 4 GiB −
1 bytes of an arena) is refused from the entry that would not fit and counted in [invalid](invalid.md), never cut
([How it works](README.md#how-it-works)).

## Parameters

| Parameter | Description |
|---|---|
| `text` | the list |
| `o` | the action and the TTL ([options](../dns-blocklist-options.md)) |

## Return value

The list.

## Complexity

Linear in the text.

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
    println("{} {} {}", b.size(), b.exceptions(), b.invalid());
}
```

Output:

```text
2 1 0
```

## See also

- [load](load.md): of files
- [sgcl::net::dns::blocklist](README.md)
