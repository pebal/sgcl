[sgcl](../../README.md) › [txt](../README.md) › [fuzzy_pattern](README.md)

# sgcl::txt::operator== (sgcl::txt::fuzzy_pattern)

```cpp
friend bool operator==(const fuzzy_pattern& a, const fuzzy_pattern& b) noexcept;
```

Whether two handles share one prepared pattern: a copy and the pattern it was copied from are equal, two patterns
prepared from the same text are not. Two that hold none are equal. `!=` is made from it by the compiler.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the patterns compared |

## Return value

`true` when the two hold the same prepared pattern, or both none.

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
    txt::fuzzy_pattern a("fuzh");
    txt::fuzzy_pattern b = a;
    txt::fuzzy_pattern c("fuzh");
    println("{} {} {}", a == b, a == c, txt::fuzzy_pattern() == txt::fuzzy_pattern());
}
```

Output:

```text
true false true
```

## See also

- [(constructor)](fuzzy_pattern.md): prepares a pattern
- [sgcl::txt::fuzzy_pattern](README.md)
