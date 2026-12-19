[sgcl](../../README.md) › [core](../README.md) › [inplace_vector](README.md)

# sgcl::inplace_vector\<T, N\>::empty

```cpp
bool empty() const noexcept;
```

Whether the vector holds no element.

## Parameters

None.

## Return value

`size() == 0`.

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
    inplace_vector<int, 4> v;
    println("{}", v.empty());
    v.push_back(1);
    println("{}", v.empty());
}
```

Output:

```text
true
false
```

## See also

- [size](size.md)
- [sgcl::inplace_vector\<T, N\>](README.md)
