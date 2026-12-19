[sgcl](../../README.md) › [core](../README.md) › [inplace_vector](README.md)

# sgcl::inplace_vector\<T, N\>::rbegin, crbegin

```cpp
reverse_iterator rbegin() noexcept;                 // (1)
const_reverse_iterator rbegin() const noexcept;     // (2)
const_reverse_iterator crbegin() const noexcept;    // (3)
```

A reverse iterator to the last element.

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
    inplace_vector<int, 4> v = {1, 2, 3};
    for (auto i = v.rbegin(); i != v.rend(); ++i) {
        print("{} ", *i);
    }
    println();
}
```

Output:

```text
3 2 1 
```

## See also

- [rend](rend.md)
- [sgcl::inplace_vector\<T, N\>](README.md)
