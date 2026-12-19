[sgcl](../../README.md) › [txt](../README.md) › [css_selector](README.md)

# sgcl::txt::css_selector::specificity

```cpp
uint32_t specificity(size_t i) const;
```

The specificity of the `i`-th complex selector of the list (Selectors Level 4, 17): its ids `a`, its classes,
attributes and pseudo-classes `b`, its types `c`, as `a << 16 | b << 8 | c`, each saturated at 255, so that a larger
number is the more specific. `:is()`, `:not()` and `:has()` count their most specific argument, `:where()` nothing,
and `:nth-child(… of S)` a pseudo-class and the most specific of `S`; the universal selector counts nothing. 0 past
[size](size.md).

## Parameters

| Parameter | Description |
|---|---|
| `i` | the complex selector |

## Return value

Its specificity.

## Complexity

Linear in the selector.

## Exceptions

`std::logic_error` on an empty selector (default-constructed).

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::css_selector s("ul li.red, #main :is(.a, #b), :where(#x) p");
    for (size_t i : range(s.size())) {
        uint32_t v = s.specificity(i);
        println("({},{},{})", v >> 16, (v >> 8) & 255, v & 255);
    }
    return 0;
}
```

Output:

```text
(0,1,2)
(2,0,0)
(0,0,1)
```

## See also

- [size](size.md), [matches](matches.md)
- [inline_css](../inline_css.md): the cascade it orders
- [css_selector](README.md)
