[sgcl](../../README.md) › [txt](../README.md) › [multi_searcher](README.md)

# sgcl::txt::multi_searcher::size

```cpp
size_t size() const noexcept;
```

The number of patterns: the indices of the occurrences are below it.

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
    println(txt::multi_searcher{"a", "b", "c"}.size());
}
```

Output:

```text
3
```

## See also

- [pattern](pattern.md)
- [sgcl::txt::multi_searcher](README.md)
