[sgcl](../../README.md) › [txt](../README.md) › [css_selector](README.md)

# sgcl::txt::css_selector::text

```cpp
const string& text() const;
```

The selector's text, as it was given.

## Parameters

None.

## Return value

The text.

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
    println(txt::css_selector("ul  >  li").text());
}
```

Output:

```text
ul  >  li
```

## See also

- [sgcl::txt::css_selector](README.md)
