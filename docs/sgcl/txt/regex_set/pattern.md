[sgcl](../../README.md) › [txt](../README.md) › [regex_set](README.md)

# sgcl::txt::regex_set::pattern

```cpp
const string& pattern(size_t i) const noexcept;
```

The pattern of index `i`, as it was given; `i` below [size](size.md).

## Parameters

| Parameter | Description |
|---|---|
| `i` | the index |

## Return value

The pattern's text.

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
    txt::regex_set s{"^GET ", "(?i)error"};
    for (size_t i : s.matches("GET /x ERROR")) {
        println("{} {}", i, s.pattern(i));
    }
}
```

Output:

```text
0 ^GET 
1 (?i)error
```

## See also

- [matches](matches.md)
- [sgcl::txt::regex_set](README.md)
