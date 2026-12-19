[sgcl](../../README.md) › [net](../README.md) › [dns](../dns/README.md) › [blocklist](README.md)

# sgcl::net::dns::blocklist::invalid

```cpp
size_t invalid() const noexcept;
```

The lines no form took, skipped, and the lines the list could not hold: a line whose entry would pass the bound of
its arenas, refused from that entry on ([How it works](README.md#how-it-works)).

## Parameters

None.

## Return value

The count.

## Complexity

Constant.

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
    println("{}", b.invalid());
}
```

Output:

```text
0
```

## See also

- [parse](parse.md)
- [sgcl::net::dns::blocklist](README.md)
