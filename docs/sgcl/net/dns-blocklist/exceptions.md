[sgcl](../../README.md) › [net](../README.md) › [dns](../dns/README.md) › [blocklist](README.md)

# sgcl::net::dns::blocklist::exceptions

```cpp
size_t exceptions() const noexcept;
```

The entries that allow (`@@`).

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
    println("{}", b.exceptions());
}
```

Output:

```text
1
```

## See also

- [parse](parse.md)
- [sgcl::net::dns::blocklist](README.md)
