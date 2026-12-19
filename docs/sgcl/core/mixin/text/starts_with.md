[sgcl](../../../README.md) › [core](../../README.md) › [mixin](../README.md) › [text](README.md)

# sgcl::mixin::text\<D, CharT, Traits\>::starts_with

```cpp
bool starts_with(view_type s) const noexcept(/* see below */);                               // (1)
bool starts_with(CharT c) const noexcept(/* see below */);                                   // (2)
template<size_t N> bool starts_with(const CharT (&s)[N]) const noexcept(/* see below */);    // (3)
template<class P> requires std::same_as<P, const CharT*> || std::same_as<P, CharT*>
bool starts_with(P s) const noexcept(/* see below */);                                       // (4)
bool starts_with(char32_t c) const noexcept(/* see below */)                                 // (5)
    requires (!std::same_as<CharT, char32_t>);
bool starts_with(int) const = delete;                                                        // (6)
bool starts_with(std::nullptr_t) const = delete;                                             // (7)
```

Checks whether the text begins with the given prefix.

1. The prefix `s`: a string, a text slice, a `std::basic_string_view`.
2. The character `c`.
3. The characters of an array, a literal, up to its first NUL or its end, never past it.
4. The characters at the pointer `s`, up to their NUL.
5. The code point `c`, encoded into the text's units: its bytes in a UTF-8 text, where `starts_with(U'ż')` is
   `starts_with("ż")`, one unit or a surrogate pair in a UTF-16 one. A value that is no code point (a surrogate,
   past U+10FFFF) has no encoding and begins no text. Takes part unless `CharT` is `char32_t`, whose code point is
   the character of (2).
6. Deleted: `'ż'` in a UTF-8 source is a multi-character literal of type `int`, which would be cut to one byte. The
   call does not compile; the character is written `U'ż'`, or as text, `"ż"`.
7. Deleted: `starts_with(nullptr)` does not compile, which would otherwise reach (1) through a null `const CharT*`
   and be read as a C string; `starts_with(0)` is refused by (6).

## Parameters

| Parameter | Description |
|---|---|
| `s` | the prefix |
| `c` | the character |

## Return value

`true` when the text begins with the prefix, `false` otherwise. Every text begins with the empty one.

## Complexity

Linear in the length of the prefix.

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
    println("{} {} {}", s.starts_with("żó"), s.starts_with(U'ż'), s.starts_with(U'ó'));

    string path = "/usr/local/bin";
    const char* root = "/usr";
    println("{} {}", path.starts_with('/'), path.starts_with(root));
    println("{}", path.as_slice(5).starts_with("local"));
}
```

Output:

```text
true true false
true true
true
```

## See also

- [ends_with](ends_with.md): checks whether the text ends with a suffix
- [find](find.md): the position of a substring or a character
- [ranges::starts_with](../../ranges/starts_with.md): the free algorithm, for any two ranges
- [sgcl::mixin::text\<D, CharT, Traits\>](README.md)
