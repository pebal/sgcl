[sgcl](../../README.md) › [txt](../README.md) › [selector_error](README.md)

# sgcl::txt::selector_error::selector_error

```cpp
selector_error(const string& message, size_t offset) noexcept;
```

Constructs the error from its sentence and the byte of the selector it is about: what [css_selector::parse](../css_selector/parse.md) makes.

## Parameters

| Parameter | Description |
|---|---|
| `message` | the sentence |
| `offset` | the byte of the selector |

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
    txt::selector_error e(string("a selector expected"), 3);
    println("{} {}", e.message(), e.offset());
}
```

Output:

```text
a selector expected 3
```

## See also

- [sgcl::txt::selector_error](README.md)
