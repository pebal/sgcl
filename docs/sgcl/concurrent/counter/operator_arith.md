[sgcl](../../README.md) › [concurrent](../README.md) › [counter](README.md)

# sgcl::concurrent::counter::operator+=, operator-=

```cpp
counter& operator+=(int64_t n) noexcept;    // (1)
counter& operator-=(int64_t n) noexcept;    // (2)
```

1. [add](add.md)`(n)`.
2. [sub](sub.md)`(n)`: `add(-n)`, and for `INT64_MIN` an add of `INT64_MIN`, its own negation.

## Parameters

| Parameter | Description |
|---|---|
| `n` | what is added or subtracted |

## Return value

`*this`.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/concurrent.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    concurrent::counter bytes;
    bytes += 1500;
    bytes -= 500;
    println("{}", bytes.value());
}
```

Output:

```text
1000
```

## See also

- [add](add.md), [sub](sub.md): the named forms
- [sgcl::concurrent::counter](README.md)
