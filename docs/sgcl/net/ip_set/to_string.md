[sgcl](../../README.md) › [net](../README.md) › [ip_set](README.md)

# sgcl::net::ip_set::to_string

```cpp
string to_string() const;
```

The set's [networks](networks.md) in their text, parted by `", "`: what [parse](parse.md) reads back as the same set.
`::ffff:0:0/96` counts as neither held nor free among the IPv6 networks: `::fffe:0:0/96` alone is written as
`::fffe:0:0/95`, beside `::fffc:0:0/95` as `::fffc:0:0/94` ([Rules](README.md#rules)).

## How it works

The set's tree of address bits is walked twice: once to count the length of the text, once to write it into the
string made for exactly that length. The string is the one allocation: no list of the networks and no string of
each network is made on the way, so the memory is the text itself, at most 20 bytes a network of IPv4 and
45 of IPv6 with the separator. [networks](networks.md) is the call when the networks are wanted as values.

## Parameters

None.

## Return value

The text; empty for the empty set.

## Complexity

Linear in the nodes held.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::ip_set s("10.0.0.0/8, 10.1.0.0/16, ::1");
    println("{}", s.to_string());
    println("{}", net::ip_set(s.to_string()) == s);
    println("{}", net::ip_set("::fffc:0:0/95, ::fffe:0:0/96").to_string());
}
```

Output:

```text
10.0.0.0/8, ::1/128
true
::fffc:0:0/94
```

## See also

- [networks](networks.md)
- [parse](parse.md)
- [ip_set](README.md)
