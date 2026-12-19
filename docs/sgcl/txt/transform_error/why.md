[sgcl](../../README.md) › [txt](../README.md) › [transform_error](README.md)

# sgcl::txt::transform_error::why

```cpp
reason why() const noexcept;
```

Returns what the error reports, for a switch: rules that are no transform are a mistake of the rules, which a
program fixes in them; a bound passed is a text the transform could not finish, which a program reports or gives
to a transform whose rules do not hand their output back to themselves without end.

## Parameters

None.

## Return value

The [reason](../transform_error-reason.md): `rules` from [find](../transliterator/find.md) and
[from_rules](../transliterator/from_rules.md), `limit_exceeded` from [transform](../transliterator/transform.md),
[transliterate](../transliterate.md) and [to_ascii](../to_ascii.md).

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
    for (const char* rules : {"a > aa;", "a > | a;"}) {
        auto made = txt::transliterator::from_rules(rules).value().transform("ab");
        if (made) {
            println("{}", *made);
            continue;
        }
        switch (made.error().why()) {
            case txt::transform_error::reason::rules: println("not a transform"); break;
            case txt::transform_error::reason::limit_exceeded: println("not finished"); break;
        }
    }
}
```

Output:

```text
aab
not finished
```

## See also

- [message](message.md): the reason in words
- [transform_error](README.md)
