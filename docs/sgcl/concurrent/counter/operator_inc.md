[sgcl](../../README.md) › [concurrent](../README.md) › [counter](README.md)

# sgcl::concurrent::counter::operator++, operator--

```cpp
counter& operator++() noexcept;    // (1)
counter& operator--() noexcept;    // (2)
```

1. [add](add.md)`(1)`.
2. [add](add.md)`(-1)`.

There is no postfix form: a counter has no value to give back without summing its cells.

## Parameters

None.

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
    concurrent::counter hits;
    ++hits;
    ++hits;
    --hits;
    println("{}", hits.value());
}
```

Output:

```text
1
```

## See also

- [add](add.md): the add itself
- [sgcl::concurrent::counter](README.md)
