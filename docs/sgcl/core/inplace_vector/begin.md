[sgcl](../../README.md) › [core](../README.md) › [inplace_vector](README.md)

# sgcl::inplace_vector\<T, N\>::begin, cbegin

```cpp
iterator begin() noexcept;                 // (1)
const_iterator begin() const noexcept;     // (2)
const_iterator cbegin() const noexcept;    // (3)
```

An iterator to the first element; `end()` when the vector is empty. Contiguous iterators: a pointer in a thin class.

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
    for (auto i = v.begin(); i != v.end(); ++i) {
        *i *= 2;
    }
    println("{} {}", v, *v.cbegin());
}
```

Output:

```text
[6, 2, 4] 6
```

## See also

- [end](end.md)
- [sgcl::inplace_vector\<T, N\>](README.md)
