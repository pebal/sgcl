[sgcl](../../README.md) › [txt](../README.md) › [css_token_error](README.md)

# sgcl::txt::css_token_error::why

```cpp
constexpr reason why() const noexcept;
```

Returns the limit the text passed, for a switch: too many tokens may be read again with a larger `max_tokens`, a
text of 4 GiB or more never.

## Parameters

None.

## Return value

The [reason](../css_token_error-reason.md).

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
    auto t = txt::css_tokens("p { color: red }", 4);
    switch (t.error().why()) {
        case txt::css_token_error::reason::too_many_tokens: println("too many tokens"); break;
        case txt::css_token_error::reason::too_large: println("too large"); break;
    }
}
```

Output:

```text
too many tokens
```

## See also

- [message](message.md): the reason in words
- [sgcl::txt::css_token_error](README.md)
