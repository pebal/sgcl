[sgcl](../../README.md) › [core](../README.md) › [inplace_vector](README.md)

# sgcl::inplace_vector\<T, N\>::reserve

```cpp
static constexpr void reserve(size_type n);
```

Nothing to reserve: the room is `N`, inside the object. `bad_alloc` when `n > N`, as C++26 says, so that code
written for `vector` learns the vector cannot hold what it is about to put in.

## Parameters

| Parameter | Description |
|---|---|
| `n` | the number of elements asked for |

## Return value

None.

## Complexity

Constant.

## Exceptions

- `bad_alloc` when `n > N`.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/inplace_vector.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    inplace_vector<int, 4> v;
    v.reserve(4);
    try {
        v.reserve(5);
    } catch (const std::bad_alloc&) {
        println("4 at most");
    }
}
```

Output:

```text
4 at most
```

## See also

- [capacity](capacity.md)
- [sgcl::inplace_vector\<T, N\>](README.md)
