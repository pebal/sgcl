[sgcl](../../README.md) › [core](../README.md) › [inplace_vector](README.md)

# sgcl::inplace_vector\<T, N\>::push_back

```cpp
reference push_back(const T& value);    // (1)
reference push_back(T&& value);         // (2)
```

Appends a copy of `value` (1) or `value` moved (2). `value` may be an element of the vector. A full vector throws, as C++26 says.

## Parameters

| Parameter | Description |
|---|---|
| `value` | the value of the element |

## Return value

A reference to the new element (C++26: `vector::push_back` returns nothing).

## Complexity

Constant.

## Exceptions

- `bad_alloc` when the vector is full; nothing changes.
- What the copy or the move of `T` throws; nothing changes.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/inplace_vector.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    inplace_vector<string, 3> v = {"a"};
    v.push_back(v[0]);
    string& b = v.push_back("b");
    println("{} {}", v, &b == &v.back());
}
```

Output:

```text
["a", "a", "b"] true
```

## See also

- [try_push_back](try_push_back.md): nullptr when full
- [unchecked_push_back](unchecked_push_back.md)
- [sgcl::inplace_vector\<T, N\>](README.md)
