[sgcl](../../README.md) › [core](../README.md) › [inplace_vector](README.md)

# sgcl::inplace_vector\<T, N\>::shrink_to_fit

```cpp
static constexpr void shrink_to_fit() noexcept;
```

Nothing to give back: the room is inside the object. Kept for code written for `vector`.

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
    v.shrink_to_fit();
    println("{} {}", v.size(), v.capacity());
}
```

Output:

```text
2 4
```

## See also

- [capacity](capacity.md)
- [sgcl::inplace_vector\<T, N\>](README.md)
