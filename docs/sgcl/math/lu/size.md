[sgcl](../../README.md) › [math](../README.md) › [lu](README.md)

# sgcl::math::lu::size

```cpp
size_t size() const noexcept;
```

The order n of the matrix factored: its rows and its columns, the length of a right-hand side.

## Parameters

None.

## Return value

n.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    math::lu f(math::matrix::identity(4));
    println("{}", f.size());
}
```

Output:

```text
4
```

## See also

- [lu](README.md)
