[sgcl](../../README.md) › [net](../README.md) › [dns](../dns/README.md) › [record](README.md)

# sgcl::net::operator==, operator!= (sgcl::net::dns::record)

```cpp
friend bool operator==(const record& a, const record& b) noexcept = default;
```

Checks whether `a` and `b` have the same fields, compared as they are: the name and the data as text, case and
spaces included (`"WWW."` is not `"www."` here, though DNS compares names without case); a record a zone gives back has
its text canonical, so two of those compare as their data. `a != b` is `!(a == b)`, rewritten by the compiler.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the records |

## Return value

`true` when every field is equal.

## Complexity

Linear in the fields' text.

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
    auto a = net::dns::record::parse("x. 60 A 192.0.2.1").value();
    net::dns::record b{.name = "x.", .type = net::dns::type::a, .ttl = 60, .data = "192.0.2.1"};
    println("{} {}", a == b, a != net::dns::record{});
}
```

Output:

```text
true true
```

## See also

- [sgcl::net::dns::record](README.md)
