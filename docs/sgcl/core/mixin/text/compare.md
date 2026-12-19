[sgcl](../../../README.md) › [core](../../README.md) › [mixin](../README.md) › [text](README.md)

# sgcl::mixin::text\<D, CharT, Traits\>::compare

```cpp
int compare(view_type s) const noexcept(/* see below */);                                     // (1)
int compare(size_type pos, size_type n, view_type s) const;                                   // (2)
int compare(size_type pos, size_type n, view_type s, size_type pos2, size_type n2) const;     // (3)
template<size_t N> int compare(size_type pos, size_type n, const CharT (&s)[N]) const;        // (4)
template<size_t N>
int compare(size_type pos, size_type n, const CharT (&s)[N], size_type pos2,                  // (5)
            size_type n2) const;
template<size_t N> int compare(const CharT (&s)[N]) const noexcept(/* see below */);          // (6)
template<class P> requires std::same_as<P, const CharT*> || std::same_as<P, CharT*>
int compare(P s) const noexcept(/* see below */);                                             // (7)
int compare(std::same_as<std::nullptr_t> auto) const = delete;                                // (8)
int compare(std::integral auto) const = delete;                                               // (9)
int compare(size_type pos, size_type n, std::same_as<std::nullptr_t> auto) const = delete;    // (10)
int compare(size_type pos, size_type n, std::integral auto) const = delete;                   // (11)
int compare(size_type pos, size_type n, std::same_as<std::nullptr_t> auto, size_type pos2,    // (12)
            size_type n2) const = delete;
int compare(size_type pos, size_type n, std::integral auto, size_type pos2,                   // (13)
            size_type n2) const = delete;
```

Compares the text, or its part `[pos, pos + n)`, with another text, as `std::basic_string_view::compare` does: by
`Traits::compare` over the shorter length, then the shorter text first. A part reaches at most to the end of its
text.

1. The text with the view `s`: a string, a text slice, a `std::basic_string_view` and a `std::basic_string` convert
   to it.
2. The part `[pos, pos + n)` with `s`.
3. The part `[pos, pos + n)` with the part `[pos2, pos2 + n2)` of `s`.
4. As (2), with `s` an array of characters, a literal.
5. As (3), with `s` an array of characters.
6. The text with an array of characters.
7. The text with the characters at the pointer `s`, up to their NUL.
8. Deleted: `compare(nullptr)` does not compile, which would otherwise reach (1) through a null `const CharT*` and be
   read as a C string.
9. Deleted: `compare(0)`, `compare(NULL)` and every other integer do not compile, as (8).
10. Deleted: `compare(pos, n, nullptr)`, as (8), against (2).
11. Deleted: `compare(pos, n, 0)` and every other integer, as (9).
12. Deleted: `compare(pos, n, nullptr, pos2, n2)`, as (8), against (3).
13. Deleted: `compare(pos, n, 0, pos2, n2)` and every other integer, as (9).

- (4–6) An array is read up to its first NUL or its end, never past it.

## Parameters

| Parameter | Description |
|---|---|
| `s` | the text to compare with |
| `pos`, `n` | the position and the length of the part of this text; `npos` for `n` is to the end |
| `pos2`, `n2` | the position and the length of the part of `s` |

## Return value

A negative value when the text, or its part, comes before `s` (or its part), zero when they are equal, a positive
value when it comes after.

## Complexity

Linear in the length of the shorter of the two texts compared.

## Exceptions

- (1), (6–7) None for a string, a text slice and a class with `as_string_view()` or an own `as_slice()`, where
  the member is `noexcept`; what the class's `as_string()` throws for a text built on each call, the member
  `noexcept` when that `as_string()` is.
- (2), (4) `out_of_range` when `pos > size()`.
- (3), (5) `out_of_range` when `pos > size()` or `pos2` is past the end of `s`.
- (2–5) What the class's `as_string()` throws as well, for a text built on each call.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    string s = "the quick brown fox";
    println("{} {}", s.compare("the quick brown fox"), s.compare("the slow") < 0);
    println("{} {}", s.compare(4, 5, "quick"), s.compare(4, 5, "a quick one", 2, 5));

    const char* fox = "fox";
    println("{} {}", s.as_slice(16).compare(fox), s.compare(s.as_slice(4)) > 0);

    try {
        s.compare(20, 1, "x");
    } catch (const out_of_range&) {
        println("out of range");
    }
}
```

Output:

```text
0 true
0 0
0 true
out of range
```

## See also

- [operator==, operator\<=\>](operator_cmp.md): the comparisons with a view, a literal or a pointer as operators
- [equal_fold](equal_fold.md): the same letters in either case
- [sgcl::mixin::text\<D, CharT, Traits\>](README.md)
