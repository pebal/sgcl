[sgcl](../../README.md) › [net](../README.md) › [simulated_network](../simulated_network/README.md) › [host](README.md)

# sgcl::net::operator==, operator!= (sgcl::net::simulated_network::host)

```cpp
friend bool operator==(const host& a, const host& b) noexcept;
```

Checks whether `a` and `b` are handles of the same host. Two handles that hold none are equal. `a != b` is
`!(a == b)`, rewritten by the compiler.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the handles to compare |

## Return value

`true` when the two hold the same host, or both none; `false` otherwise.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::simulated_network sim;
    auto a = sim.add_host("a");
    auto copy = a;
    auto b = sim.add_host("b");
    println("{} {} {}", a == copy, a == b, a != b);
}
```

Output:

```text
true false true
```

## See also

- [(constructor)](simulated_network-host.md): a copy that is the same host
- [sgcl::net::simulated_network::host](README.md)
