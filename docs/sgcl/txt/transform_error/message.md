[sgcl](../../README.md) › [txt](../README.md) › [transform_error](README.md)

# sgcl::txt::transform_error::message

```cpp
string message() const noexcept;
```

Why, a sentence: what in the rules or the ID is wrong, or, for `limit_exceeded`, which bound of
[transform](../transliterator/transform.md) the text passed — its growth, the work of the call, or rules applied without
moving on — with the bound's figures.

The sentence was escaped once, when the error was made ([transform_error](transform_error.md)), and is given back as
it was stored: in the text from outside it quotes (a piece of the rules, an ID), valid UTF-8 is kept as it is, and
what a terminal or a log would act on — the C0 controls, DEL, the C1 controls, U+2028 and U+2029, the controls of
bidirectional text — and bytes that are not UTF-8 are written as `\xHH`, each byte in two upper-case hex digits.

## Parameters

None.

## Return value

The sentence.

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
    println("{}", txt::transliterator::find("Klingon-Latin").error().message());
    auto grow = txt::transliterator::from_rules("a > aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa | a;").value();
    println("{}", grow.transform("a").error().message());
    return 0;
}
```

Output:

```text
no transform of the name Klingon-Latin
transform: the text would grow past 32 times its length and 1 Mi code points
```

## See also

- [offset](offset.md)
- [transform_error](README.md)
