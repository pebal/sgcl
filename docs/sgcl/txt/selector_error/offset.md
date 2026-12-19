[sgcl](../../README.md) › [txt](../README.md) › [selector_error](README.md)

# sgcl::txt::selector_error::offset

```cpp
size_t offset() const noexcept;
```

The byte of the selector where the reading stopped.

## Parameters

None.

## Return value

The byte.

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
    println(txt::css_selector::parse("li:nth-child(x)").error().offset());
}
```

Output:

```text
13
```

## See also

- [message](message.md)
- [sgcl::txt::selector_error](README.md)
