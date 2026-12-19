[sgcl](../../README.md) › [txt](../README.md) › [css_token_error](README.md)

# sgcl::txt::css_token_error::message

```cpp
string message() const noexcept;
```

Returns the reason in words, for a log line or a reply: `"css_tokens: more than max_tokens tokens"` or
`"css_tokens: a text of 4 GiB or more"`. The string is made when it is called; the error itself holds none.

## Parameters

None.

## Return value

The text of the [reason](../css_token_error-reason.md).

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
    auto t = txt::css_tokens("a b c", 1);
    println("refused: {}", t.error().message());
}
```

Output:

```text
refused: css_tokens: more than max_tokens tokens
```

## See also

- [why](why.md): the reason itself
- [sgcl::txt::css_token_error](README.md)
