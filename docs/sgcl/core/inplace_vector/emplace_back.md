[sgcl](../../README.md) › [core](../README.md) › [inplace_vector](README.md)

# sgcl::inplace_vector\<T, N\>::emplace_back

```cpp
template<class... Args>
reference emplace_back(Args&&... args);
```

Makes an element at the end from `args`. The vector must have room: a full one throws, as C++26 says.

## Parameters

| Parameter | Description |
|---|---|
| `args` | the arguments of the constructor of `T` |

## Return value

A reference to the new element.

## Complexity

Constant.

## Exceptions

- `bad_alloc` when the vector is full; nothing changes.
- What the constructor of `T` throws; nothing changes.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/inplace_vector.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    inplace_vector<pair<int, string>, 2> v;
    v.emplace_back(1, "one");
    auto& e = v.emplace_back(2, "two");
    println("{} {}", v.size(), e.second);
    try {
        v.emplace_back(3, "three");
    } catch (const std::bad_alloc&) {
        println("full");
    }
}
```

Output:

```text
2 two
full
```

## See also

- [try_emplace_back](try_emplace_back.md): nullptr when full
- [unchecked_emplace_back](unchecked_emplace_back.md)
- [sgcl::inplace_vector\<T, N\>](README.md)
