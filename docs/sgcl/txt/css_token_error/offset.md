[sgcl](../../README.md) › [txt](../README.md) › [css_token_error](README.md)

# sgcl::txt::css_token_error::offset

```cpp
constexpr size_t offset() const noexcept;
```

The byte of the text where the reading stopped: for more than `max_tokens` tokens, the end of the last token taken
(0 when none was); for a text of 4 GiB or more, 0.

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
    string css = "a{b:c}";
    auto t = txt::css_tokens(css, 3);
    println("{}", css.as_string_view().substr(0, t.error().offset()));
}
```

Output:

```text
a{b
```

## See also

- [why](why.md): the limit the text passed
- [sgcl::txt::css_token_error](README.md)
