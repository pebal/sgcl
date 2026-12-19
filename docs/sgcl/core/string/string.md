[sgcl](../../README.md) › [core](../README.md) › [string](README.md)

# sgcl::string::string

```cpp
constexpr basic_string() noexcept = default;                                           // (1)
constexpr basic_string(std::nullptr_t) = delete;                                       // (2)
template<size_t N> basic_string(const CharT (&s)[N]);                                  // (3)
template<class P> requires std::same_as<P, const CharT*> || std::same_as<P, CharT*>
basic_string(P s);                                                                     // (4)
basic_string(const CharT* s, size_type n);                                             // (5)
explicit basic_string(view_type s);                                                    // (6)
template<class A>
basic_string(const std::basic_string<CharT, Traits, A>& s);                            // (7)
template<class V>
requires std::is_convertible_v<const V&, view_type>
      && (!std::is_convertible_v<const V&, const CharT*>)
      && (!std::is_same_v<std::remove_cvref_t<V>, basic_string>)
explicit basic_string(const V& v);                                                     // (8)
template<class X>
requires std::is_same_v<CharT, char> && req::declares<X, family::text>
      && (!std::is_same_v<X, basic_string>) && (!std::is_same_v<X, slice_type>)
basic_string(const X& x) noexcept(/* see below */);                                    // (9)
basic_string(size_type n, CharT c);                                                    // (10)
template<std::input_iterator It> basic_string(It first, It last);                      // (11)
template<std::forward_iterator It> basic_string(It first, It last);                    // (12)
basic_string(std::initializer_list<CharT> il);                                         // (13)
basic_string(const slice_type& v);                                                     // (14)
template<class B>
requires (sizeof(CharT) == 1) && req::declares<B, family::bytes>
      && (!req::declares<B, family::text>)
explicit basic_string(const B& bytes);                                                 // (15)
template<class B, class E>
requires (sizeof(CharT) == 1) && req::declares<B, family::bytes>
      && (!req::declares<B, family::text>)
explicit basic_string(const expected<B, E>& bytes);                                    // (16)
explicit basic_string(span<const byte> bytes) requires (sizeof(CharT) == 1);           // (17)
basic_string(const basic_string&) noexcept = default;                                  // (18)
basic_string(basic_string&&) noexcept = default;                                       // (19)
template<std::ranges::input_range R>
basic_string(from_range_t, R&& r);                                                     // (20)
```

Constructs a string from what a `std::string` is made of, from any text of the library or the program, and from
bytes. The characters are copied once into the string's object, made at its size on the managed heap; a string of
no characters, from whichever source, is the empty string, which is null and allocates nothing.

1. The empty string.
2. Deleted: `string(nullptr)` does not compile, nor does `string s = 0`, which a `std::string` before C++23 takes and
   reads through.
3. The characters of the array `s` (a literal) up to its first NUL or its end, whichever comes first: an array filled
   to the brim has no NUL and is not read past its end. The better match for an array than (4), so an array never
   decays into a pointer read by `strlen`.
4. The characters `s` points at, up to its NUL; a null pointer is the empty string, as a
   [slice](../slice/README.md) reads one. Takes part only for `CharT*` and `const CharT*`: no other pointer converts
   (`const unsigned char*`, `const int*`).
5. The `n` characters at `s`, NULs included.
6. The characters of the view `s`, a [string_view](../aliases.md) (`std::basic_string_view`), copied. Explicit, as
   in `std`: a view has no owner to share, so its copy is spelled at the call, `string(view)`, and a view never
   becomes a string unseen. `string s = view` does not compile, nor does a view given to a function that takes a
   `const string&`, nor a lambda taking a `const string&` for a text a hook hands out as a view (a password the
   library zeroes after the call would be kept in an unzeroed copy); the call writes `string(view)`. The
   assignment from a view stays, as `std::string`'s does ([operator=](operator_assign.md)). A conditional between a
   string and a view, `ok ? name : view`, is a view.
7. The characters of a `std::basic_string`, copied: implicit, so a function that takes a `const string&` takes a
   `std::string` as it is. The one way a `std::string` enters the library's text.
8. The characters of anything else a `view_type` is made of, a type of the program's that converts to a view, as
   `std::string` takes it. Explicit, as in `std`. Takes part only for what does not convert to a pointer and is
   neither a string, a `std::basic_string`, which takes (7), nor a member of `family::text`, which takes (9); a
   slice of the string's characters takes (14), the better match.
9. Any other member of [family::text](../family/text.md) — a class of the program's, a type declared through
   `family_traits` — implicitly, for a `string` alone: its own `as_string()` where it has one (the string it keeps,
   or the string it builds for the call, which becomes this string with no second copy), else a string of its
   `as_slice()` (the same object when the slice is the whole of a string, a copy of the characters otherwise). A
   string and a text slice have (18) and (14) of their own.
10. `n` copies of the character `c`.
11. The characters of the range `[first, last)` of a single-pass iterator: gathered first, as their number is not
    known, then copied once into the string's object.
12. The characters of the range `[first, last)` of a forward iterator: counted first, and written in place into an
    object of that size.
13. The characters of `il`.
14. The characters of the slice `v`, implicitly: a slice converts to a string by itself, so the pieces of
    [substr](substr.md), the trims and [split](split.md) go where a string is taken as they are. When the slice is
    the whole of a string, the result is that string's object again, with no copy, at any length; a part of a
    string, or a slice of anything else (a vector's characters, a class of the program's text), is copied into a
    new string.
15. The bytes of a member of [family::bytes](../family/bytes.md) that is not a text — a `slice<const byte>`, a
    `vector<byte>`, an `array<byte, N>`, a `dynamic_array<byte>`, an `inplace_vector<byte, N>`, a class of the
    program's — read through its `as_span()` and taken for the characters as they are: what a decryption, a
    decoding or a file read gave back, when it is text. Nothing checks that they are UTF-8; `txt::decode` with the
    strict policy does. Takes part only for a string of one-byte characters (`string`, `u8string`), and explicit,
    since bytes are not always text: `string text(opened)`.
16. An [expected](../expected/README.md) of such an object, passed whole (`string(io::read_file(p))`), taken as its
    value: copied as the object of (15) is, with no `*` at the call; without a value, `bad_expected_access<E>` with
    the error's message. Explicit, as (15) is. An `expected` of a text is not taken here: it converts to its value,
    which the forms above take.
17. The bytes of the span, the same way: bytes from anywhere else, a `std::vector<byte>` or a `std::array<byte, N>`
    as they are, a stack buffer as `span<const byte>(p, n)`. (15) and (17) are the pair a function that keeps bytes
    takes; a container of `uint8_t` is a range of characters, (20).
18. A copy of the word: the same object as the string copied.
19. A copy of the word as well, as the move of a `tracked_ptr` is: the moved-from string keeps its value.
20. The characters of the range `r`, in its one spelling, C++23's, `string(from_range, r)`: a range of characters
    that is no text — a view of characters, a `vector<char>`, a `std::deque` of them, a `std::vector<uint8_t>` — each
    element converted to a `CharT`, implicitly; the end of `r` may be a sentinel of another type than its iterator. A
    forward range is counted first and written in place, as (12); a single-pass range gathered first, as (11). Every
    kind of text keeps a constructor of its own: an array (3), a pointer (4), a view (6, explicit), a `std::string`
    (7), a member of `family::text` (9) and a slice (14); a range given without the tag, `string(r)`, does not
    compile. `r | ranges::to<string>()` builds a string by it.

## Parameters

| Parameter | Description |
|---|---|
| `s` | the characters: an array, a pointer to a NUL-terminated text, a pointer to `n` characters, a view, a `std::basic_string` |
| `n` | (5) the number of characters at `s`; (10) the number of copies of `c` |
| `v` | (8) a value a view is made of; (14) a slice of characters |
| `x` | a member of `family::text` |
| `c` | the character repeated |
| `first`, `last` | the range of the characters |
| `il` | the list of the characters |
| `bytes` | the bytes taken for the characters: a member of `family::bytes`, an expected of one, or a span |
| `r` | the range of the characters |

## Complexity

- (1), (18–19) Constant.
- (3–8), (10–13), (15–17), (20) Linear in the number of characters: one allocation, none for the empty string.
- (9) What the member's `as_string()` costs, and no more (a string it keeps: constant; a string it builds: its
  building); without one, as (14) of its slice.
- (14) Constant when the slice is the whole of a string, at any length; linear in its size otherwise.

## Exceptions

- (1), (18–19) None.
- (3–8), (10–17), (20) `length_error` when the characters are more than [max_size()](max_size.md), before the
  string's object is made.
- (9) What the member's `as_string()` throws, or, without one, its `as_slice()`; none, and the constructor
  `noexcept`, when that method is `noexcept`.
- (11–12), (20) What the iterators throw.
- (16) `bad_expected_access<E>` with the error's message when `bytes` holds no value, before anything is made.

## Notes

A string is made once, at its size. A text that comes in pieces is gathered and made a string once:
[concat](concat.md) of a few known pieces, [join](join.md) of a range of them, each one allocation, rather than a
string grown by `+`.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <list>
#include <string>
#include <vector>

using namespace sgcl;

int main() {
    string empty;
    string greeting = "hello, world";
    char brim[3] = {'a', 'b', 'c'};  // no NUL: read to the end of the array
    string letters = brim;
    string hello("hello, world", 5);
    string stars(3, '*');
    std::list<char> chars = {'x', 'y', 'z'};
    string from_list(chars.begin(), chars.end());
    string listed = {'o', 'k'};
    std::string built = "std";
    string from_std = built;
    println("{} {} {} {} {} {} {} {}", empty.size(), greeting, letters, hello, stars, from_list,
            listed, from_std);

    string_slice whole = greeting;
    string again = whole;
    string world(greeting.as_slice(7));
    println("{} {} {}", again.object() == greeting.object(), world,
            world.object() == greeting.object());

    vector<byte> payload = {byte('h'), byte('i')};
    string text(payload);  // a member of family::bytes
    std::vector<byte> plain = {byte('o'), byte('k')};
    string from_plain(plain);  // through span<const byte>
    string copy = greeting;
    string moved = std::move(copy);
    println("{} {} {} {} {}", text, from_plain, copy.object() == greeting.object(), moved, copy);

    string_view read_only = "only read";
    string from_view(read_only);  // a copy, spelled
    println("{} {}", from_view, from_view == read_only);
}
```

Output:

```text
0 hello, world abc hello *** xyz ok std
true world false
hi ok true hello, world hello, world
only read true
```

## See also

- [operator=](operator_assign.md): assigns another string, or a new one made of characters
- [as_slice, operator slice_type](as_slice.md): the characters as a slice that holds the object
- [concat](concat.md), [join](join.md): one string of pieces, made once
- [to_string](../to_string.md): a number as a string
- [sgcl::string](README.md)
