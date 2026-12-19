[sgcl](../../README.md) › [txt](../README.md) › [css_token_error](README.md)

# sgcl::txt::css_token_error::css_token_error

```cpp
constexpr css_token_error(reason r, size_t offset) noexcept;
```

Constructs the error of the reason `r` at the byte `offset`: what [css_tokens](../css_tokens.md) returns, and what a
test or a function of the program's own that passes the tokenizer's failures on compares with.

## Parameters

| Parameter | Description |
|---|---|
| `r` | the [reason](../css_token_error-reason.md) |
| `offset` | the byte of the text where the reading stopped |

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
    txt::css_token_error e(txt::css_token_error::reason::too_large, 0);
    println("{}", e.message());
}
```

Output:

```text
css_tokens: a text of 4 GiB or more
```

## See also

- [why](why.md), [offset](offset.md): the reason and the byte given back
- [sgcl::txt::css_token_error](README.md)
