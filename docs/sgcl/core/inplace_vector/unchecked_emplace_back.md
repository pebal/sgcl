[sgcl](../../README.md) › [core](../README.md) › [inplace_vector](README.md)

# sgcl::inplace_vector\<T, N\>::unchecked_emplace_back

```cpp
template<class... Args>
reference unchecked_emplace_back(Args&&... args);
```

Makes an element at the end from `args`, the room not checked: the vector must not be full (a debug build stops otherwise). For a loop that checked the room once for all its elements.

## Parameters

| Parameter | Description |
|---|---|
| `args` | the arguments of the constructor of `T` |

## Return value

A reference to the new element.

## Complexity

Constant.

## Exceptions

What the constructor of `T` throws; nothing changes.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/inplace_vector.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    inplace_vector<int, 4> v;
    for (int i : range(4)) {
        v.unchecked_emplace_back(i * i);
    }
    println("{}", v);
}
```

Output:

```text
[0, 1, 4, 9]
```

## See also

- [emplace_back](emplace_back.md): checked
- [sgcl::inplace_vector\<T, N\>](README.md)
