[sgcl](../../README.md) › [txt](../README.md)

# sgcl::txt::number_parse_error

```cpp
#include <sgcl/txt/number_parse.h>   // or <sgcl/txt.h>

namespace sgcl::txt {
    class number_parse_error {
    public:
        using families = sgcl::families<sgcl::family::error>;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::txt::number_parse_error` is why a text is not a number, a percent or an amount in a locale's form: a sentence
and the byte of the text where the reading stopped. It is the error of the `expected` that
[parse_number](../parse_number.md), [parse_decimal](../parse_decimal.md), [parse_percent](../parse_percent.md) and
[parse_currency](../parse_currency.md) return; nothing throws it.

## Rules

- Declares [family::error](../../core/family/error.md), the family of the library's errors: a function over any of them,
  `const req::declares<family::error> auto&`, takes it, and the text they share is the error's own
  [message](message.md).

## Member functions

| Function | Description |
|---|---|
| [(constructor)](number_parse_error.md) | constructs the error from a sentence and an offset |

#### Observers

| Function | Description |
|---|---|
| [message](message.md) | the sentence, with the place in the text |
| [offset](offset.md) | the byte of the text where the reading stopped |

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
    auto n = txt::parse_number("12,5x", txt::locale("pl"));
    println("{} {}", n.error().offset(), n.error().message());
}
```

Output:

```text
4 sgcl::txt: a character that is no part of a number here (at byte 4 of the text)
```

## See also

- [parse_number](../parse_number.md)
- [sgcl::txt](../README.md)
- [family::error](../../core/family/error.md): the family of the library's errors, taken by `const req::declares<family::error> auto&`
