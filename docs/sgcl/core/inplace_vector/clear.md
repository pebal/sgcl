[sgcl](../../README.md) › [core](../README.md) › [inplace_vector](README.md)

# sgcl::inplace_vector\<T, N\>::clear

```cpp
void clear() noexcept;
```

Destroys every element (their slots zeroed for an element that may hold a tracked word).

## Parameters

None.

## Return value

None.

## Complexity

Linear in the number of elements.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/inplace_vector.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    inplace_vector<string, 4> v = {"a", "b"};
    v.clear();
    println("{} {}", v.empty(), v.capacity());
}
```

Output:

```text
true 4
```

## See also

- [erase](erase.md)
- [resize](resize.md)
- [sgcl::inplace_vector\<T, N\>](README.md)
