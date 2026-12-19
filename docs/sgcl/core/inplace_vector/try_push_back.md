[sgcl](../../README.md) › [core](../README.md) › [inplace_vector](README.md)

# sgcl::inplace_vector\<T, N\>::try_push_back

```cpp
pointer try_push_back(const T& value);    // (1)
pointer try_push_back(T&& value);         // (2)
```

Appends a copy of `value` (1) or `value` moved (2) when the vector has room; `nullptr` when it is full, and then `value` is left as it was, not moved from.

## Parameters

| Parameter | Description |
|---|---|
| `value` | the value of the element |

## Return value

A pointer to the new element, or `nullptr`.

## Complexity

Constant.

## Exceptions

- What the copy or the move of `T` throws; nothing changes.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/inplace_vector.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    inplace_vector<string, 1> v = {"kept"};
    string s = "mine";
    println("{} {}", v.try_push_back(std::move(s)) == nullptr, s);
}
```

Output:

```text
true mine
```

## See also

- [push_back](push_back.md): throws when full
- [sgcl::inplace_vector\<T, N\>](README.md)
