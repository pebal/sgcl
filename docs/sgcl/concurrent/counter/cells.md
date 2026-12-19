[sgcl](../../README.md) › [concurrent](../README.md) › [counter](README.md)

# sgcl::concurrent::counter::cells

```cpp
size_t cells() const noexcept;
```

The cells the adds are spread over: 0 while every add has gone to the one word, then, from the first collision of two
adds, the cells made for the processor's threads (a power of two from 2 to 64).

## Parameters

None.

## Return value

The number of cells, or 0.

## Complexity

Constant: one atomic load.

## Exceptions

None.

## Example

```cpp
#include <sgcl/concurrent.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    concurrent::counter c;
    c.add(5);
    println("{}", c.cells());  // one thread never collides with itself
}
```

Output:

```text
0
```

## See also

- [add](add.md): where an add goes
- [sgcl::concurrent::counter](README.md)
