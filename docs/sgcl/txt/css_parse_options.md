[sgcl](../README.md) › [txt](README.md)

# sgcl::txt::css_parse_options

```cpp
#include <sgcl/txt/css.h>   // or <sgcl/txt.h>

namespace sgcl::txt {
    struct css_parse_options {
        size_t max_tokens = size_t(1) << 22;
        size_t max_depth = 1024;
    };
}
```

How much of a sheet [css_stylesheet::parse](css_stylesheet/parse.md) reads: a sheet from outside the program is
bounded by its tokens and by how deep its blocks go.

## Member objects

| Field | Description |
|---|---|
| `max_tokens` | the most tokens read; past them the rest of the text is not read (an error says so); 2^22 by default |
| `max_depth` | the deepest block read as rules; a block nested deeper is kept as its text; 1024 by default |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    auto sheet = txt::css_stylesheet::parse("@media a { @media b { c { d: e } } }", {.max_depth = 1});
    println("{} [{}]", sheet.rules().size(), sheet.rules()[1].block);
    return 0;
}
```

Output:

```text
2 [ c { d: e } ]
```

## See also

- [css_stylesheet::parse](css_stylesheet/parse.md)
