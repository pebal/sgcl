[sgcl](../../README.md) › [encoding](../README.md) › [mime](README.md)

# sgcl::encoding::operator==, operator!= (sgcl::encoding::mime)

```cpp
friend bool operator==(const mime& a, const mime& b) noexcept;
```

Whether the two have the same type, the same subtype and the same parameters with the same values, in any order. The
names are lower-cased already; the values are compared exactly. `!=` is its negation.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the types |

## Return value

`true` when they are the same type.

## Complexity

Quadratic in the parameters.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    encoding::mime a("text/plain; charset=utf-8; format=flowed");
    encoding::mime b("TEXT/Plain; Format=flowed; CHARSET=utf-8");
    println("{} {}", a == b, a == encoding::mime("text/plain; charset=UTF-8; format=flowed"));
}
```

Output:

```text
true false
```

## See also

- [sgcl::encoding::mime](README.md)
