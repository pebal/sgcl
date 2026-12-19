[sgcl](../../README.md) › [core](../README.md) › [inplace_vector](README.md)

# sgcl::inplace_vector\<T, N\>::end, cend

```cpp
iterator end() noexcept;                 // (1)
const_iterator end() const noexcept;     // (2)
const_iterator cend() const noexcept;    // (3)
```

An iterator past the last element.

## Parameters

None.

## Return value

The iterator.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/inplace_vector.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    inplace_vector<int, 4> v = {3, 1, 2};
    println("{}", v.end() - v.begin());
}
```

Output:

```text
3
```

## See also

- [begin](begin.md)
- [sgcl::inplace_vector\<T, N\>](README.md)
