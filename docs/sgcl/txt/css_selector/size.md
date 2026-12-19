[sgcl](../../README.md) › [txt](../README.md) › [css_selector](README.md)

# sgcl::txt::css_selector::size

```cpp
size_t size() const;
```

The complex selectors of the list: `a, b > c` is two. Each has its own [specificity](specificity.md) and may be
matched alone ([matches](matches.md)).

## Parameters

None.

## Return value

Their number.

## Complexity

Constant.

## Exceptions

`std::logic_error` on an empty selector (default-constructed).

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    println("{}", txt::css_selector("a, b > c, :is(d, e)").size());
    return 0;
}
```

Output:

```text
3
```

## See also

- [specificity](specificity.md)
- [css_selector](README.md)
