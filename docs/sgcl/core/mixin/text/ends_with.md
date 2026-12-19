[sgcl](../../../README.md) › [core](../../README.md) › [mixin](../README.md) › [text](README.md)

# sgcl::mixin::text\<D, CharT, Traits\>::ends_with

```cpp
bool ends_with(view_type s) const noexcept(/* see below */);                               // (1)
bool ends_with(CharT c) const noexcept(/* see below */);                                   // (2)
template<size_t N> bool ends_with(const CharT (&s)[N]) const noexcept(/* see below */);    // (3)
template<class P> requires std::same_as<P, const CharT*> || std::same_as<P, CharT*>
bool ends_with(P s) const noexcept(/* see below */);                                       // (4)
bool ends_with(char32_t c) const noexcept(/* see below */)                                 // (5)
    requires (!std::same_as<CharT, char32_t>);
bool ends_with(int) const = delete;                                                        // (6)
bool ends_with(std::nullptr_t) const = delete;                                             // (7)
```

Checks whether the text ends with the given suffix.

1. The suffix `s`: a string, a text slice, a `std::basic_string_view`.
2. The character `c`.
3. The characters of an array, a literal, up to its first NUL or its end, never past it.
4. The characters at the pointer `s`, up to their NUL.
5. The code point `c`, encoded into the text's units: its bytes in a UTF-8 text, where `ends_with(U'ł')` is
   `ends_with("ł")`, one unit or a surrogate pair in a UTF-16 one. A value that is no code point (a surrogate, past
   U+10FFFF) has no encoding and ends no text. Takes part unless `CharT` is `char32_t`, whose code point is the
   character of (2).
6. Deleted: `'ł'` in a UTF-8 source is a multi-character literal of type `int`, which would be cut to one byte. The
   call does not compile; the character is written `U'ł'`, or as text, `"ł"`.
7. Deleted: `ends_with(nullptr)` does not compile, which would otherwise reach (1) through a null `const CharT*` and
   be read as a C string; `ends_with(0)` is refused by (6).

## Parameters

| Parameter | Description |
|---|---|
| `s` | the suffix |
| `c` | the character |

## Return value

`true` when the text ends with the suffix, `false` otherwise. Every text ends with the empty one.

## Complexity

Linear in the length of the suffix.

## Exceptions

None for a string, a text slice and a class with `as_string_view()` or an own `as_slice()`, where the member is
`noexcept`; what the class's `as_string()` throws for a text built on each call, the member `noexcept` when that
`as_string()` is.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    string s = "żółw";
    println("{} {} {}", s.ends_with("łw"), s.ends_with(U'w'), s.ends_with(U'ł'));

    string file = "notes.txt";
    const char* extension = ".txt";
    println("{} {}", file.ends_with('t'), file.ends_with(extension));
    println("{}", file.as_slice(0, 5).ends_with("es"));
}
```

Output:

```text
true true false
true true
true
```

## See also

- [starts_with](starts_with.md): checks whether the text starts with a prefix
- [rfind](rfind.md): the position of the last occurrence of a substring or a character
- [ranges::ends_with](../../ranges/ends_with.md): the free algorithm, for any two ranges
- [sgcl::mixin::text\<D, CharT, Traits\>](README.md)
