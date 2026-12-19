[sgcl](../../README.md) › [txt](../README.md)

# sgcl::txt::selector_error

```cpp
#include <sgcl/txt/css.h>   // or <sgcl/txt.h>

namespace sgcl::txt {
    class selector_error {
    public:
        using families = sgcl::families<sgcl::family::error>;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::txt::selector_error` is why a text given to [css_selector::parse](../css_selector/parse.md) is not a
selector: a sentence and the byte of the text where it went wrong. It is the error of the `expected` that `parse`
returns; the constructor from a literal and [html_node::select](../html_node/select.md) throw it inside
`bad_expected_access<selector_error>`.

## Rules

- Declares [family::error](../../core/family/error.md), the family of the library's errors: a function over any of them,
  `const req::declares<family::error> auto&`, takes it, and the text they share is the error's own
  [message](message.md).

## Member functions

| Function | Description |
|---|---|
| [(constructor)](selector_error.md) | constructs the error from a sentence and an offset |

#### Observers

| Function | Description |
|---|---|
| [message](message.md) | the sentence, with the place in the selector |
| [offset](offset.md) | the byte of the selector where it went wrong |

## Non-member functions

| Function | Description |
|---|---|
| [operator==](operator_cmp.md) | compares two errors |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    string typed = "div > > p";
    auto s = txt::css_selector::parse(typed);
    println(typed);
    println("{}^ {}", string(" ").repeat(s.error().offset()), s.error().message());
}
```

Output:

```text
div > > p
      ^ sgcl::txt::css_selector: a selector expected (at byte 6 of the selector)
```

## See also

- [css_selector](../css_selector/README.md)
- [sgcl::txt](../README.md)
- [family::error](../../core/family/error.md): the family of the library's errors, taken by `const req::declares<family::error> auto&`
