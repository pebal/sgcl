[sgcl](../../README.md) › [net](../README.md) › [dns](../dns/README.md) › [blocklist](README.md)

# sgcl::net::dns::blocklist::size

```cpp
size_t size() const noexcept;
```

The entries that block: a name and a form each (a name both exact and with its subtree counts twice).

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
    println("{}", b.size());
}
```

Output:

```text
2
```

## See also

- [parse](parse.md)
- [sgcl::net::dns::blocklist](README.md)
