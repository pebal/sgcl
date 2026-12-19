[sgcl](../../README.md) › [txt](../README.md) › [multi_searcher](README.md)

# sgcl::txt::multi_searcher::pattern

```cpp
const string& pattern(size_t i) const noexcept;
```

The pattern of index `i`, as it was given; `i` below [size](size.md).

## Parameters

| Parameter | Description |
|---|---|
| `i` | the index |

## Return value

The pattern.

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
    txt::multi_searcher s{"kot", "pies"};
    println(s.pattern(s.find("mój pies")->pattern));
}
```

Output:

```text
pies
```

## See also

- [find](find.md)
- [sgcl::txt::multi_searcher](README.md)
