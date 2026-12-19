[sgcl](../../README.md) › [txt](../README.md) › [selector_error](README.md)

# sgcl::txt::selector_error::message

```cpp
string message() const noexcept;
```

The sentence: what is wrong, and at which byte of the selector.

## Parameters

None.

## Return value

The sentence.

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
    println(txt::css_selector::parse("a::after").error().message());
}
```

Output:

```text
sgcl::txt::css_selector: a pseudo-element selects no element (at byte 1 of the selector)
```

## See also

- [offset](offset.md)
- [sgcl::txt::selector_error](README.md)
