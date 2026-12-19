[sgcl](../../README.md) › [core](../README.md) › [unicode](README.md)

# sgcl::unicode::equal_fold

```cpp
static constexpr /* unspecified */ equal_fold {};

template<class... T> requires (std::same_as<T, char32_t> && ...)
constexpr auto operator()(T... c) const noexcept;                      // (1)
template<class... T> requires (!(std::same_as<T, char32_t> && ...))
constexpr auto operator()(T...) const noexcept = delete;               // (2)
```

An object called as a function of two code points, `unicode::equal_fold(a, b)`.

1. Checks whether the two code points are the same letter in either case, by the simple case folding
   (`CaseFolding.txt`, C and S), as Go's `unicode.SimpleFold` does: equal, or equal by `to_lower`, or equal by
   `to_upper`, or one of the four pairs the folding joins without a mapping, `U'ϑ'` and `U'ϴ'` (U+03D1, U+03F4),
   U+0390 and U+1FD3, U+03B0 and U+1FE3, U+FB05 and U+FB06. So `U'ς'`, the final sigma, and `U'Σ'` are one
   letter, as are `U'σ'` and `U'Σ'`. The Turkish `U'İ'` (U+0130) and `U'ı'` (U+0131) are each equal only to itself,
   although their mappings reach `i` and `I`, as the folding leaves them: `"admın"` is not `"ADMIN"`. The result is
   a `bool`.
2. Every other argument is refused: a `char`, an `int`, a `char8_t`, a `char16_t`, a `wchar_t`.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the code points, the arguments of (1) |

## Return value

`true` when the two are the same letter in either case.

## Complexity

Constant: at most four case mappings.

## Exceptions

None.

## Notes

A string's `equal_fold` ([mixin::text](../mixin/text/README.md)) compares two texts code point by code point by this, what
Go's `strings.EqualFold` does; a [regex](../../txt/regex/README.md) under `(?i)` compares by it too.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    println("{} {}", unicode::equal_fold(U'ς', U'Σ'), unicode::equal_fold(U'ż', U'Ż'));
    println("{} {}", unicode::equal_fold(U'ż', U'z'), unicode::equal_fold(U'ı', U'I'));
    println("{}", string("Łódź").equal_fold("ŁÓDŹ"));
}
```

Output:

```text
true true
false false
true
```

## See also

- [to_lower](to_lower.md), [to_upper](to_upper.md): the mappings it compares by
- [sgcl::unicode](README.md)
