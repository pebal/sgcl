[sgcl](../../README.md) › [net](../README.md) › [dns](../dns/README.md) › [tsig_key](README.md)

# sgcl::net::dns::tsig_key::operator==

```cpp
friend bool operator==(const tsig_key& a, const tsig_key& b) noexcept;
```

Whether `a` and `b` are the same key object: copies of one handle. Two keys made apart from the same text are not
the same object, though they sign alike. `!=` is its negation.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the handles |

## Return value

`true` for copies of one handle.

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
    auto key = net::dns::tsig_key::generate("k.");
    net::dns::tsig_key same = key;
    println("{} {}", same == key, net::dns::tsig_key(key.to_string().as_string_view()) == key);
}
```

Output:

```text
true false
```

## See also

- [operator bool](operator_bool.md)
- [tsig_key](README.md)
