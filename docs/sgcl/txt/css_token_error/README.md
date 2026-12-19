[sgcl](../../README.md) › [txt](../README.md)

# sgcl::txt::css_token_error

```cpp
#include <sgcl/txt/css.h>   // or <sgcl/txt.h>

namespace sgcl::txt {
    class css_token_error {
    public:
        using families = sgcl::families<sgcl::family::error>;

        enum class reason : uint8_t;
    };
}
```

`sgcl::txt::css_token_error` is why a text gave [css_tokens](../css_tokens.md) no tokens: the limit it passed, its
[reason](../css_token_error-reason.md), and the byte of the text where the reading stopped. It is the error of the
`expected` that `css_tokens` returns. A value of 16 bytes, trivially copyable, made without an allocation; its
[message](message.md) is a string made when it is called.

## Rules

- Declares [family::error](../../core/family/error.md), the family of the library's errors: a function over any of them,
  `const req::declares<family::error> auto&`, takes it, and the text they share is the error's own
  [message](message.md).

## Member types

| Type | Definition |
|---|---|
| [reason](../css_token_error-reason.md) | the limit the text passed: `too_many_tokens`, `too_large` |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](css_token_error.md) | constructs the error of a reason and a byte |

#### Observers

| Function | Description |
|---|---|
| [why](why.md) | the reason |
| [offset](offset.md) | the byte of the text where the reading stopped |
| [message](message.md) | the reason in words |

## Non-member functions

| Function | Description |
|---|---|
| [operator==, operator!=](operator_cmp.md) | compares two errors by their reasons and bytes |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    auto t = txt::css_tokens("a b", 2);
    bool too_many = t.error().why() == txt::css_token_error::reason::too_many_tokens;
    println("{} {}", too_many, t.error().offset());
    println("{}", t.error().message());
}
```

Output:

```text
true 2
css_tokens: more than max_tokens tokens
```

## See also

- [css_tokens](../css_tokens.md): what gives it
- [selector_error](../selector_error/README.md): why a text is not a selector
- [sgcl::txt](../README.md)
- [family::error](../../core/family/error.md): the family of the library's errors, taken by `const req::declares<family::error> auto&`
