[sgcl](../../README.md) › [txt](../README.md) › [css_selector](README.md)

# sgcl::txt::css_selector::operator bool

```cpp
explicit operator bool() const noexcept;
```

Whether the handle holds a selector: `false` for a default-constructed one, `true` for one made by a
[constructor](css_selector.md) or by [parse](parse.md) and for its copies.

## Parameters

None.

## Return value

`true` when the handle holds a selector.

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
    txt::css_selector s;
    println("{}", bool(s));
    try {
        println("{}", s.size());
    } catch (const std::logic_error& e) {
        println("{}", e.what());
    }
    s = txt::css_selector("a, b");
    println("{} {}", bool(s), s.size());
}
```

Output:

```text
false
sgcl::txt::css_selector: an operation on an empty handle (default-constructed)
true 2
```

## See also

- [(constructor)](css_selector.md): a selector that holds none
- [sgcl::txt::css_selector](README.md)
