[sgcl](../../README.md) › [txt](../README.md) › [regex_set](README.md)

# sgcl::txt::regex_set::size

```cpp
size_t size() const noexcept;
```

The number of patterns in the set: the indices of [matches](matches.md) are below it.

## Parameters

None.

## Return value

The number of patterns.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    println(txt::regex_set{"a", "b", "a"}.size());
}
```

Output:

```text
3
```

## See also

- [pattern](pattern.md)
- [sgcl::txt::regex_set](README.md)
