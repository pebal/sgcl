[sgcl](../../README.md) › [core](../README.md) › [inplace_vector](README.md)

# sgcl::inplace_vector\<T, N\>::pop_back

```cpp
void pop_back() noexcept;
```

Destroys the last element; the vector must not be empty (a debug build stops otherwise). For an element that may
hold a tracked word its slot is zeroed after it.

## Parameters

None.

## Return value

None.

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
    v.pop_back();
    println("{}", v);
}
```

Output:

```text
[1, 2]
```

## See also

- [push_back](push_back.md)
- [erase](erase.md)
- [sgcl::inplace_vector\<T, N\>](README.md)
