[sgcl](../../README.md) › [net](../README.md) › [dns](../dns/README.md) › [blocklist](README.md)

# sgcl::net::dns::blocklist::blocklist

```cpp
blocklist();                                                                 // (1)
explicit blocklist(const vector<string>& entries, const options& o = {});    // (2)
blocklist(const blocklist& other) noexcept;                                  // (3), implicitly declared
```

1. A list that blocks nothing.
2. A list of the entries, each in one of the list's [forms](README.md#rules); one in none is counted in
   [invalid](invalid.md).
3. A copy: the same list. A move copies it too: a moved-from list is the same list.

## Parameters

| Parameter | Description |
|---|---|
| `entries` | the entries, a line each |
| `o` | the action and the TTL ([options](../dns-blocklist-options.md)) |
| `other` | the handle copied |

## Complexity

- (1), (3) Constant.
- (2) Linear in the entries.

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
    net::dns::blocklist b({"||doubleclick.net^", "/ads[0-9]+/"});
    println("{} {} {}", b.contains("ad.doubleclick.net."), b.size(), b.invalid());
}
```

Output:

```text
true 1 1
```

## See also

- [parse](parse.md)
- [sgcl::net::dns::blocklist](README.md)
