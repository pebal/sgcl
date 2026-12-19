[sgcl](../../../README.md) › [core](../../README.md) › [mixin](../README.md) › [text](README.md)

# sgcl::mixin::text\<D, CharT, Traits\>::contains

```cpp
bool contains(view_type s) const noexcept(/* see below */);                               // (1)
bool contains(CharT c) const noexcept(/* see below */);                                   // (2)
template<size_t N> bool contains(const CharT (&s)[N]) const noexcept(/* see below */);    // (3)
template<class P> requires std::same_as<P, const CharT*> || std::same_as<P, CharT*>
bool contains(P s) const noexcept(/* see below */);                                       // (4)
bool contains(char32_t c) const noexcept(/* see below */)                                 // (5)
    requires (!std::same_as<CharT, char32_t>);
bool contains(int) const = delete;                                                        // (6)
bool contains(std::nullptr_t) const = delete;                                             // (7)
```

Checks whether the text contains a substring or a character: `find(s) != npos`.

1. The substring `s`: a string, a text slice, a `std::basic_string_view`.
2. The character `c`.
3. The characters of an array, a literal, up to its first NUL or its end, never past it.
4. The characters at the pointer `s`, up to their NUL.
5. The code point `c`, encoded into the text's units and searched as a substring: its bytes in a UTF-8 text, where
   `contains(U'😀')` is `contains("😀")`, one unit or a surrogate pair in a UTF-16 one. A value that is no code
   point (a surrogate, past U+10FFFF) has no encoding and is in no text, not as the U+FFFD it would be written as.
   Takes part unless `CharT` is `char32_t`, whose code point is the character of (2).
6. Deleted: `'ż'` in a UTF-8 source is a multi-character literal of type `int`, which would be cut to one byte. The
   call does not compile; the character is written `U'ż'`, or as text, `"ż"`.
7. Deleted: `contains(nullptr)` does not compile, which would otherwise reach (1) through a null `const CharT*` and
   be read as a C string; `contains(0)` is refused by (6).

## Parameters

| Parameter | Description |
|---|---|
| `s` | the substring to look for |
| `c` | the character to look for |

## Return value

`true` when the text contains the substring or the character, `false` otherwise. Every text contains the empty one.

## Complexity

Linear in the size of the text, times the length of the substring at worst.

## Exceptions

None for a string, a text slice and a class with `as_string_view()` or an own `as_slice()`, where the member is
`noexcept`; what the class's `as_string()` throws for a text built on each call, the member `noexcept` when that
`as_string()` is.

## Notes

On a text slice, `contains` is `mixin::text`'s (a substring or a character), not
[mixin::container_ops](../container_ops/README.md)'s of an element: the slice says which, since a name in two bases is
ambiguous. It declares its own `contains` of a view, of a `CharT`, of a `char32_t` and a deleted one of an `int`,
which call these.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    string s = "Łódź nad Wisłą 😀";
    println("{} {} {}", s.contains("nad"), s.contains(U'ą'), s.contains(U'ż'));
    println("{} {}", s.contains('W'), s.contains(U'😀'));

    string_slice word = s.as_slice(0, 7);
    println("{} {}", word.contains("ódź"), word.contains(U'W'));
}
```

Output:

```text
true true false
true true
true false
```

## See also

- [find](find.md): the position of a substring or a character
- [starts_with](starts_with.md), [ends_with](ends_with.md): the substring at the start, at the end
- [mixin::container_ops](../container_ops/README.md): `contains` of an element, in the other containers
- [ranges::contains_subrange](../../ranges/contains_subrange.md): the free algorithm, for any two ranges
- [sgcl::mixin::text\<D, CharT, Traits\>](README.md)
