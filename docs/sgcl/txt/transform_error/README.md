[sgcl](../../README.md) › [txt](../README.md)

# sgcl::txt::transform_error

```cpp
#include <sgcl/txt/transliterate.h>   // or <sgcl/txt.h>

namespace sgcl::txt {
    class transform_error {
    public:
        using families = sgcl::families<sgcl::family::error>;

        enum class reason : uint8_t;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

Why an ID names no transform ([find](../transliterator/find.md)), or a text of rules is not one
([from_rules](../transliterator/from_rules.md)), or a text was not transformed
([transform](../transliterator/transform.md), [transliterate](../transliterate.md), [to_ascii](../to_ascii.md)): its
[reason](../transform_error-reason.md), a sentence, and a byte — of the rules where the reading stopped (0 for an
ID), or of the text where the run being transformed began. It is the error of the `expected` those functions return,
and what the `bad_expected_access<transform_error>` of a [constructor](../transliterator/transliterator.md) carries.

## Rules

- Declares [family::error](../../core/family/error.md), the family of the library's errors: a function over any of them,
  `const req::declares<family::error> auto&`, takes it, and the text they share is the error's own
  [message](message.md).
- A reason, a number and a sentence (a string of the library, shared by copies): copied freely.

## Member types

| Type | Definition |
|---|---|
| [reason](../transform_error-reason.md) | what failed: `rules`, `limit_exceeded` |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](transform_error.md) | makes the error |

#### Observers

| Function | Description |
|---|---|
| [why](why.md) | the reason |
| [offset](offset.md) | the byte of the rules, or of the text |
| [message](message.md) | why, in words |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    auto t = txt::transliterator::from_rules("a > $missing;");
    println("{}: {}", t.error().offset(), t.error().message());
    auto loop = txt::transliterator::from_rules("a > | a;").value();
    auto made = loop.transform("aa");
    bool limit = made.error().why() == txt::transform_error::reason::limit_exceeded;
    println("{} {}", limit, made.error().offset());
    return 0;
}
```

Output:

```text
4: a variable used before it is defined
true 0
```

## See also

- [transliterator](../transliterator/README.md)
- [family::error](../../core/family/error.md): the family of the library's errors, taken by `const req::declares<family::error> auto&`
