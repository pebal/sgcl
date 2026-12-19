[sgcl](../../README.md) › [txt](../README.md) › [transliterator](README.md)

# sgcl::txt::operator== (sgcl::txt::transliterator)

```cpp
friend bool operator==(const transliterator& a, const transliterator& b) noexcept;
```

Whether `a` and `b` are one transform: one find or from_rules and its copies.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the transforms |

## Return value

Whether they share it.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::transliterator a("Greek-Latin");
    auto b = a;
    println("{} {}", a == b, a == txt::transliterator("Greek-Latin"));
    return 0;
}
```

Output:

```text
true false
```

## See also

- [transliterator](README.md)
