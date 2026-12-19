[sgcl](../../README.md) › [net](../README.md) › [ip_set](README.md)

# sgcl::net::ip_set::parse

```cpp
static expected<ip_set, io::error> parse(string_view text) noexcept;
```

A set of the networks (`"10.0.0.0/8"`) and addresses (`"192.0.2.1"`, a network of one address) of the text, parted by
commas or blanks (spaces, tabs, line ends): a list of a configuration file or an option. Each as
[ip_network::parse](../ip_network/parse.md) or [ip_address::parse](../ip_address/parse.md) reads it.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the list; empty, the empty set |

## Return value

The set. Or `net::errc::invalid_address`, the path the word that is neither.

## Complexity

Linear in the text.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    auto trusted = net::ip_set::parse("10.0.0.0/8,\n  2001:db8::/32 192.0.2.1");
    println("{}", trusted->to_string());
    println("{}", net::ip_set::parse("10.0.0.0/8, nonsense").error().message());
}
```

Output:

```text
10.0.0.0/8, 192.0.2.1/32, 2001:db8::/32
parse IP set nonsense: invalid address
```

## See also

- [to_string](to_string.md)
- [ip_set](README.md)
