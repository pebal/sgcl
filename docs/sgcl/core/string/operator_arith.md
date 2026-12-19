[sgcl](../../README.md) › [core](../README.md) › [string](README.md)

# sgcl::operator+ (sgcl::string)

```cpp
namespace sgcl {
    template<class CharT, class Traits>
    basic_string<CharT, Traits> operator+(const basic_string<CharT, Traits>& a,                              // (1)
                                          const basic_string<CharT, Traits>& b);
    template<class CharT, class Traits>
    basic_string<CharT, Traits> operator+(const basic_string<CharT, Traits>& a,                              // (2)
                                          std::type_identity_t<std::basic_string_view<CharT, Traits>> b);
    template<class CharT, class Traits>
    basic_string<CharT, Traits> operator+(std::type_identity_t<std::basic_string_view<CharT, Traits>> a,     // (3)
                                          const basic_string<CharT, Traits>& b);
    template<class CharT, class Traits, size_t N>
    basic_string<CharT, Traits> operator+(const basic_string<CharT, Traits>& a,                              // (4)
                                          const CharT (&b)[N]);
    template<class CharT, class Traits, class P>
    requires std::same_as<P, const CharT*> || std::same_as<P, CharT*>
    basic_string<CharT, Traits> operator+(const basic_string<CharT, Traits>& a, P b);                        // (5)
    template<class CharT, class Traits, size_t N>
    basic_string<CharT, Traits> operator+(const CharT (&a)[N],                                               // (6)
                                          const basic_string<CharT, Traits>& b);
    template<class CharT, class Traits, class P>
    requires std::same_as<P, const CharT*> || std::same_as<P, CharT*>
    basic_string<CharT, Traits> operator+(P a, const basic_string<CharT, Traits>& b);                        // (7)
    template<class CharT, class Traits>
    basic_string<CharT, Traits> operator+(const basic_string<CharT, Traits>& a, CharT b);                    // (8)
    template<class CharT, class Traits>
    basic_string<CharT, Traits> operator+(CharT a, const basic_string<CharT, Traits>& b);                    // (9)
    template<class CharT, class Traits>
    basic_string<CharT, Traits> operator+(const basic_string<CharT, Traits>& a,                              // (10)
                                          std::nullptr_t) = delete;
    template<class CharT, class Traits>
    basic_string<CharT, Traits> operator+(std::nullptr_t,                                                    // (11)
                                          const basic_string<CharT, Traits>& b) = delete;
    template<class CharT, class Traits>
    basic_string<CharT, Traits> operator+(const basic_string<CharT, Traits>& a,                              // (12)
                                          const slice<const CharT>& b);
    template<class CharT, class Traits>
    basic_string<CharT, Traits> operator+(const slice<const CharT>& a,                                       // (13)
                                          const basic_string<CharT, Traits>& b);
    template<class CharT>
    basic_string<CharT> operator+(const slice<const CharT>& a, const slice<const CharT>& b);                 // (14)
    template<class CharT, size_t N>
    basic_string<CharT> operator+(const slice<const CharT>& a, const CharT (&b)[N]);                         // (15)
    template<class CharT, size_t N>
    basic_string<CharT> operator+(const CharT (&a)[N], const slice<const CharT>& b);                         // (16)
    template<class CharT, class P>
    requires std::same_as<P, const CharT*> || std::same_as<P, CharT*>
    basic_string<CharT> operator+(const slice<const CharT>& a, P b);                                         // (17)
    template<class CharT, class P>
    requires std::same_as<P, const CharT*> || std::same_as<P, CharT*>
    basic_string<CharT> operator+(P a, const slice<const CharT>& b);                                         // (18)
    template<class CharT>
    basic_string<CharT> operator+(const slice<const CharT>& a, CharT b);                                     // (19)
    template<class CharT>
    basic_string<CharT> operator+(CharT a, const slice<const CharT>& b);                                     // (20)
}
```

Returns a new string of the characters of `a` followed by those of `b`, built once: the two lengths are summed, and
both texts are written into one object of that size. The result is a new object even when one side is empty; only
an empty result is the empty string, with no object. One side is a string or a piece of text, a slice of characters
`slice<const CharT>` (`string_slice` for `char`), such as the pieces of [substr](substr.md), the trims and
[split](split.md).

1. Two strings.
2. A string and a view: a `std::basic_string_view`, or anything else that converts to one, such as a
   `std::basic_string` or a slice of characters that may be written, `slice<CharT>`; a text slice takes (12).
3. A view and a string.
4. A string and an array (a literal), read up to its first NUL or its end, whichever comes first.
5. A string and a pointer, `CharT*` or `const CharT*`, read up to its NUL.
6. An array (a literal) and a string.
7. A pointer and a string.
8. A string and a character.
9. A character and a string.
10. Deleted: `s + nullptr` does not compile, nor do `s + 0` and `s + NULL`, which would otherwise reach (2) through a
    null `const CharT*` and be read as a C string.
11. Deleted: `nullptr + s`, `0 + s` and `NULL + s` do not compile, as (10).
12. A string and a piece of text.
13. A piece of text and a string.
14. Two pieces of text.
15. A piece of text and an array (a literal), read up to its first NUL or its end, whichever comes first.
16. An array (a literal) and a piece of text.
17. A piece of text and a pointer, `CharT*` or `const CharT*`, read up to its NUL.
18. A pointer and a piece of text.
19. A piece of text and a character.
20. A character and a piece of text.

- (8–9), (19–20) The character is a `CharT`: a `char32_t` or an `int` (`'ż'` is an `int`) does not compile.
- (12–20) The piece is read where it lies, through its view. The result never shares or keeps the slice's owner: it
  is a new string even when the piece is the whole of a string and the other side is empty, so `piece + ""` is a
  string of its own, not the string the piece is of.
- (14–20) The character type `CharT` is one of `char`, `wchar_t`, `char8_t`, `char16_t` and `char32_t`, and the
  result a `basic_string<CharT>` with the default traits: with no string in the call, nothing names other traits.
- (12–20) A piece of text with a `std::string_view`, a `std::string` or a text of the program has no form, and the
  call does not compile: with no string in the call, no string names the character type and the traits a view is
  read with, as the string of (2–3) does; the forms of a piece take `CharT` from both sides as they are and convert
  neither. Such a pair is one string by [concat](concat.md), `string::concat(piece, view)`, one allocation, or
  `string(piece) + view`, which copies the piece once more.
- (12–20) A piece of text with `nullptr` or `0` does not compile either: no form takes them.

## Parameters

| Parameter | Description |
|---|---|
| `a` | the text that comes first |
| `b` | the text that comes second |

## Return value

The new string; (14–20) a `basic_string<CharT>`.

## Complexity

- (1–9), (12–20) Linear in the sum of the lengths: one allocation, none when both are empty.
- (10–11) Deleted.

## Exceptions

- (1–9), (12–20) `length_error` when the sum of the lengths is above [max_size()](max_size.md), before anything is
  allocated.
- (10–11) Deleted.

## Notes

A string is never grown by `a + b + c`, or by `+` in a loop: each `+` is a string of its own, made and dropped, and
its characters are copied again by the next one, so a loop of `+` costs the square of the length. A few known pieces
are one string by [concat](concat.md), a range of them by [join](join.md): their lengths summed first, and each
character written once.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <string>

using namespace sgcl;

int main() {
    string name = "alice";
    std::string domain = "example.com";
    string greeting = "hello, " + name;
    string exclaimed = greeting + '!';
    string address = name + domain;
    println("{} | {} | {}", greeting, exclaimed, address);

    string file = "report.txt";
    string backup = file.trim_suffix(".txt") + ".bak";  // a piece and a literal
    string rotated = name.substr(1) + name.front();  // a piece and a character
    string twice = name.substr(1) + name;  // a piece and a string
    println("{} | {} | {}", backup, rotated, twice);

    string email = string::concat(name, '@', domain);  // three pieces: one string, not two
    println("{} {}", email, (name + "").object() == name.object());
}
```

Output:

```text
hello, alice | hello, alice! | aliceexample.com
report.bak | licea | licealice
alice@example.com false
```

## See also

- [concat](concat.md): one string of a few pieces in order, made once
- [join](join.md): one string of the parts with a separator between each two
- [sgcl::string](README.md)
