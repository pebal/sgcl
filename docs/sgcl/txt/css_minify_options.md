[sgcl](../README.md) › [txt](README.md)

# sgcl::txt::css_minify_options

```cpp
#include <sgcl/txt/css.h>   // or <sgcl/txt.h>

namespace sgcl::txt {
    struct css_minify_options {
        bool keep_license_comments = true;
    };
}
```

How [minify_css](minify_css.md) treats comments.

## Member objects

| Field | Description |
|---|---|
| `keep_license_comments` | a comment beginning `/*!` at the top level kept (before the rules, after a first `@charset` without a block); true by default |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    string css = "/*! (c) us */ a { b: c }";
    println("{}", txt::minify_css(css));
    println("{}", txt::minify_css(css, {.keep_license_comments = false}));
    return 0;
}
```

Output:

```text
/*! (c) us */a{b:c}
a{b:c}
```

## See also

- [minify_css](minify_css.md)
