[sgcl](../README.md) › [txt](README.md) › [css_token_error](css_token_error/README.md)

# sgcl::txt::css_token_error::reason

```cpp
#include <sgcl/txt/css.h>   // or <sgcl/txt.h>

namespace sgcl::txt {
    class css_token_error {
    public:
        enum class reason : uint8_t {
            too_many_tokens,
            too_large
        };
    };
}
```

The limit a text given to [css_tokens](css_tokens.md) passed, as [why](css_token_error/why.md) returns it. In either
case `css_tokens` gives no tokens; the [offset](css_token_error/offset.md) of the error says where the reading
stopped.

| Value | Description |
|---|---|
| `too_many_tokens` | more than `max_tokens` tokens: the offset is the end of the last token taken, 0 when none was |
| `too_large` | a text of 4 GiB or more: the offset is 0 |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    auto t = txt::css_tokens("a{b:c}", 0);
    bool too_many = t.error().why() == txt::css_token_error::reason::too_many_tokens;
    println("{} {}", too_many, t.error().offset());
}
```

Output:

```text
true 0
```

## See also

- [css_token_error](css_token_error/README.md)
