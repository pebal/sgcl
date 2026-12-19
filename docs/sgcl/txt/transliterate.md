[sgcl](../README.md) › [txt](README.md)

# sgcl::txt::transliterate

```cpp
#include <sgcl/txt/transliterate.h>   // or <sgcl/txt.h>

namespace sgcl::txt {
    expected<string, transform_error> transliterate(const string& text,
                                                    const string& id = string("Any-Latin"));
}
```

The text by a built-in transform ([transliterator](transliterator/README.md)), `Any-Latin` by default: each run of a
script in Latin. The ID is a literal of the program: one that names no transform throws; an ID from outside is
[found](transliterator/find.md). The bounds of [transform](transliterator/transform.md) hold, and a text that passes
one is the error, as there: a program that wants the string reads `.value()`, or tests the result first.

Every built-in transform has been run over the whole of Unicode, and makes at most 21 code points of one at any step
(U+FDFA inside `Any-Latin`), under the growth bound of 32 times the text; U+FDFA repeated to any length is given its
whole result. That is a measurement, not a promise: the rules of some built-ins hand what they wrote back to
themselves through the cursor (`Greek-Latin`, `Hebrew-Latin`, `Han-Latin` and others that `Any-Latin` reaches), so
their tables do not put the bounds out of reach, and the result is an `expected`.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the text |
| `id` | the transform |

## Return value

The text transformed, or a [transform_error](transform_error/README.md) of the reason `limit_exceeded` when the text
passed a bound of [transform](transliterator/transform.md).

## Complexity

As [find](transliterator/find.md) and [transform](transliterator/transform.md).

## Exceptions

`bad_expected_access<transform_error>` for an ID that names no transform.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    println("{}", txt::transliterate("Привет мир").value());
    println("{}", txt::transliterate("안녕하세요").value());
    if (auto latin = txt::transliterate("नमस्ते", "Devanagari-Latin")) {
        println("{}", *latin);
    } else {
        println("{}", latin.error().message());
    }
    return 0;
}
```

Output:

```text
Privet mir
annyeonghaseyo
namastē
```

## See also

- [transliterator](transliterator/README.md), [to_ascii](to_ascii.md)
- [transform_error](transform_error/README.md)
