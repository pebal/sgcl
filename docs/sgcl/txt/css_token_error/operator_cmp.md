[sgcl](../../README.md) › [txt](../README.md) › [css_token_error](README.md)

# sgcl::txt::operator==, operator!= (sgcl::txt::css_token_error)

```cpp
friend constexpr bool operator==(const css_token_error& a, const css_token_error& b) noexcept;
```

Compares two errors: equal when they have the same reason at the same byte. The `!=` is the one C++ writes from this
`==`. A `css_token_error` compares with no other error.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the errors to compare |

## Return value

`true` when `a` and `b` have the same reason and the same offset.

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
    auto t = txt::css_tokens("a b", 2);
    txt::css_token_error at_2(txt::css_token_error::reason::too_many_tokens, 2);
    println("{}", t.error() == at_2);
}
```

Output:

```text
true
```

## See also

- [why](why.md), [offset](offset.md): what is compared
- [sgcl::txt::css_token_error](README.md)
