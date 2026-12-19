[sgcl](../../README.md) › [core](../README.md) › [inplace_vector](README.md)

# sgcl::inplace_vector\<T, N\>::unchecked_push_back

```cpp
reference unchecked_push_back(const T& value);    // (1)
reference unchecked_push_back(T&& value);         // (2)
```

Appends a copy of `value` (1) or `value` moved (2), the room not checked: the vector must not be full (a debug build stops otherwise).

## Parameters

| Parameter | Description |
|---|---|
| `value` | the value of the element |

## Return value

A reference to the new element.

## Complexity

Constant.

## Exceptions

What the copy or the move of `T` throws; nothing changes.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/inplace_vector.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    inplace_vector<int, 4> v;
    if (v.capacity() - v.size() >= 2) {
        v.unchecked_push_back(1);
        v.unchecked_push_back(2);
    }
    println("{}", v);
}
```

Output:

```text
[1, 2]
```

## See also

- [push_back](push_back.md): checked
- [sgcl::inplace_vector\<T, N\>](README.md)
