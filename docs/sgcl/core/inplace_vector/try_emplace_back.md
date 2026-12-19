[sgcl](../../README.md) › [core](../README.md) › [inplace_vector](README.md)

# sgcl::inplace_vector\<T, N\>::try_emplace_back

```cpp
template<class... Args>
pointer try_emplace_back(Args&&... args);
```

Makes an element at the end from `args` when the vector has room; `nullptr` when it is full, nothing made and `args` untouched.

## Parameters

| Parameter | Description |
|---|---|
| `args` | the arguments of the constructor of `T` |

## Return value

A pointer to the new element, or `nullptr`.

## Complexity

Constant.

## Exceptions

- What the constructor of `T` throws; nothing changes.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/inplace_vector.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    inplace_vector<int, 1> v;
    println("{}", *v.try_emplace_back(5));
    println("{}", v.try_emplace_back(6) == nullptr);
}
```

Output:

```text
5
true
```

## See also

- [emplace_back](emplace_back.md): throws when full
- [sgcl::inplace_vector\<T, N\>](README.md)
