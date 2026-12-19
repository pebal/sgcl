[sgcl](../../../README.md) › [core](../../README.md) › [mixin](../README.md)

# sgcl::mixin::text\<D, CharT, Traits\>

```cpp
#include <sgcl/core/mixin/text.h>   // or <sgcl/core.h>

namespace sgcl::mixin {
    template<class D, class CharT = char, class Traits = std::char_traits<CharT>>
    class text;
}
```

`mixin::text<D>` is the provider of [family::text](../../family/text.md): the shared code of the texts of the
library, which a member derives beside the line that declares the family. It works over the contract — the class's
`as_string()`, a `string` of its characters, or its `as_slice()`, a `slice<const CharT>` with their owner, at least
one of them the class's own, and the optional `as_string_view()`, a view of characters that live as long as the
object — and gives the class what every text of the library answers: the form of the contract it lacks
([as_string](as_string.md), [as_slice](as_slice.md)), [is_string](is_string.md), [as_span](as_span.md) (the contract
of [family::bytes](../../family/bytes.md)), the read side of `std::string_view` as members — `as_string_view()` and
the implicit conversion to a `basic_string_view<CharT, Traits>` (the standard's view under the library's name,
[string_view](../../aliases.md) for `char`), `length`, `at`, `copy`, `compare`, `starts_with`, `ends_with`,
`contains`, `find`, `rfind`, `find_first_of` and the rest, `str()` as a `std::basic_string`, `npos` — the Unicode
members, and the comparisons with every other text. [string](../../string/README.md) and [slice\<const
CharT\>](../../slice/README.md) carry it, so a piece of a string answers what the string does; the operations that
cut pieces (`substr`, `trim`, `split`) stay with the class, which returns them as slices of the same object. Like
every provider it is a static interface, with no virtual method and no state, and it is never a parameter type; how
a function takes any text is on [the family's page](../../family/text.md) ([the families](../../family/README.md)).

## Rules

- **The one check.** The provider's constructor asserts, where the class is complete, that the class gives at least
  one of `as_string()`, `as_slice()` and `as_string_view()`, and its message names the three; a class with none of
  them does not compile. The class's own method hides the provider's by ordinary lookup, in the program and in the
  provider's body alike, whatever its overloads (`string::as_slice()` and `as_slice(pos, n)` are the string's). The
  default constructor and the destructor are public, so an aggregate of the program initializes its base with braces
  (`name{{}, …}`); the copy constructor and the copy assignment are protected, so a provider is never taken by
  value.
- **The character type.** `CharT` is `char` for the texts of the family, UTF-8 ([utf8](../../utf8/README.md)),
  whose `size()` counts bytes; the wide strings and slices of the library derive the provider with their own `CharT`
  and declare no `family::text`: UTF-16 in a `char16_t` text (and a `wchar_t` one where `wchar_t` has 16 bits),
  whose `size()` counts units and where a code point past U+FFFF is a surrogate pair; a code point a unit in a
  `char32_t` text (and a 32-bit `wchar_t` one). The provider adds `runes()`, `rune_count()`, `decode(pos)`,
  `is_valid_utf8()`; in every text but a `char32_t` one a `char32_t` as a character wherever a `CharT` is
  (`find(U'ż')`, `contains`, `rfind`, `starts_with`, `ends_with`, `find_first_of` and the other three), encoded into
  the text's units (a value that is no code point is found nowhere), and a `std::u32string_view` as a set of
  characters where a view is (`find_first_of(U"«»")` and the other three), the text walked by code points;
  `equal_fold`; and it deletes the `int` overloads, because `'ż'` in a UTF-8 source is an `int`. The white space
  `trim()` and `fields()` skip and the case `to_lower()` maps are Unicode's (`unicode::is_space`,
  `unicode::to_lower`), taken a code point at a time, a UTF-16 surrogate pair one letter; the white space of a wide
  string, all of it below U+FFFF, a unit at a time.
- A text given to a member as an array of characters (a literal) is read up to its first NUL or its end, never past
  it; as a pointer (`CharT*` or `const CharT*`, no other) up to its NUL. An array does not decay into the pointer:
  an array filled to the brim has no NUL and is not read past its end.
- **The families it looks at.** [family::text](../../family/text.md) of the other operand, for `char`: the
  comparisons take any member of the family, whether or not it derives the provider; the wide texts, which have no
  family, compare with a class that derives `mixin::text` of the same character type. Of the class's own families it
  looks at none.

## How it works

**What it reads, and what each read costs.** Every operation of the read side runs on a `basic_string_view` over the
class's characters, found in one order: `as_string_view()` where the class has it, read with nothing copied; else
the class's own `as_slice()`, a slice copy per read (three words and the owner's barrier); else the string the class
builds with its own `as_string()`, one call per read, whatever it costs the class, the string held for the length of
the operation. A `string` and a text slice have `as_string_view()`, so their operations copy nothing.

**What it derives, and at what cost.** `as_string()` of a class with an own slice: the same object when the slice is
the whole of a string, else a copy of the characters, one allocation; of a class with a view alone, a copy.
`as_slice()` of a class with an own string: the string's object, shared, constant; of a class with a view alone, a
new string of the characters on every call, which the slice holds. `is_string()`: `true`, the text being a string
value of the object's own; a class whose `as_string()` may stand in for a value of another kind (a document node)
answers with an `is_string()` of its own. `as_span()`, `as_string_view()`, the conversion to the view and `at()`
exist only over **stable characters** — a view, or an own slice — since what they return must outlive the call: a
text built on each call (`as_string()` alone) has none of them, and is no member of `family::bytes`. Every other
member works on every class, over the text held for the call.

## Template parameters

| Parameter | Description |
|---|---|
| `D` | The class that carries the provider and names itself: `basic_string<CharT, Traits>`, `slice<const CharT>` (and `slice<CharT>`), or a class of the program. It gives at least one of `as_string()`, `as_slice()` and `as_string_view()`, which every member reads its characters through. |
| `CharT` | The character type: `char` (the family's text), `char8_t` (UTF-8: a code point in one to four units), `wchar_t`, `char16_t`, `char32_t`. The members declared with `requires (sizeof(CharT) == 1)` are for the one-byte types alone, those with `requires (!std::same_as<CharT, char32_t>)` for every type but `char32_t`, whose `CharT` overloads take a code point already. |
| `Traits` | The character traits of the view, `std::char_traits<CharT>` by default. |

## Member types

| Type | Definition |
|---|---|
| `view_type` | `basic_string_view<CharT, Traits>`, the standard's `std::basic_string_view<CharT, Traits>`; `string_view` for `char` |
| `size_type` | `size_t` |

## Member objects

| Constant | Value | Description |
|---|---|---|
| `npos` | `view_type::npos` | what a search returns when it finds nothing, and the position or length that means "to the end"; `static constexpr size_type` |

## Member functions

| Function | Description |
|---|---|
| `(constructor)` | public and defaulted: the one check, that the class gives one of `as_string()`, `as_slice()`, `as_string_view()`; the copy constructor and the copy assignment protected |
| `(destructor)` | public and defaulted |

#### The contract

| Function | Description |
|---|---|
| [as_string](as_string.md) | the characters as a `string`, derived where the class has `as_slice()` or `as_string_view()` alone |
| [as_slice](as_slice.md) | the characters as a slice with their owner, derived where the class has `as_string()` or `as_string_view()` alone |
| [is_string](is_string.md) | `true`: the text is a string value of its own |
| [as_span](as_span.md) | the bytes of the characters as a `span<const byte>`, over stable characters |

#### Element access

| Function | Description |
|---|---|
| [at](at.md) | access the character at a position, with bounds checking; over stable characters |

#### Capacity

| Function | Description |
|---|---|
| [length](length.md) | the number of characters |

#### Operations

| Function | Description |
|---|---|
| [as_string_view, operator view_type](as_string_view.md) | the characters as a `basic_string_view`, by a call or implicitly; over stable characters |
| [str](str.md) | the characters as a `std::basic_string` |
| [copy](copy.md) | copies characters into an array |
| [compare](compare.md) | compares with another text |
| [starts_with](starts_with.md) | checks whether the text starts with a prefix |
| [ends_with](ends_with.md) | checks whether the text ends with a suffix |
| [contains](contains.md) | checks whether the text contains a substring or a character |

#### Search

| Function | Description |
|---|---|
| [find](find.md) | finds the first occurrence of a substring or a character |
| [rfind](rfind.md) | finds the last occurrence of a substring or a character |
| [find_first_of](find_first_of.md) | finds the first character that is in a set |
| [find_last_of](find_last_of.md) | finds the last character that is in a set |
| [find_first_not_of](find_first_not_of.md) | finds the first character that is not in a set |
| [find_last_not_of](find_last_not_of.md) | finds the last character that is not in a set |

#### Unicode

| Function | Description |
|---|---|
| [runes](runes.md) | the code points of a UTF-8 text, decoded as they are walked |
| [rune_count](rune_count.md) | the number of code points |
| [decode](decode.md) | the code point at a byte position, with its width |
| [is_valid_utf8](is_valid_utf8.md) | checks whether every sequence of a UTF-8 text is valid |
| [equal_fold](equal_fold.md) | checks whether two texts are the same letters in either case |

## Non-member functions

| Function | Description |
|---|---|
| [operator==, operator\<=\>](operator_cmp.md) | compare two objects of the class, the class with another member of the family, and with a view, a `std::basic_string`, a literal or a pointer, by the characters |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    string s = "key = value";
    string_slice v = s.as_slice(6);
    string_view view = v;  // the conversion: what a function that only reads takes
    println("{}", view);
    println("{} {} {} {}", s.starts_with("key"), v.contains('a'), v.find("lu"), s.compare(v) < 0);
    println("{} {}", s.as_span().size(), v.is_string());
}
```

Output:

```text
value
true true 2 true
11 true
```

A class of the program derives the provider for the read side and gives one form of the contract; what the
provider derives depends on which:

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

// as_slice() alone: the characters of a string the object keeps. as_string()
// is derived (the same object for the whole of a string), and the characters
// are stable, so as_string_view(), as_span() and at() exist
class token
: public mixin::text<token> {
public:
    using families = sgcl::families<family::text>;

    explicit token(string_slice text) : _text(text) {}
    string_slice as_slice() const noexcept { return _text; }

private:
    string_slice _text;
};

// as_string() alone: the text is built on each call. as_slice() is derived (a
// slice of the string built, which it holds); there is no view and no span
class counter
: public mixin::text<counter> {
public:
    using families = sgcl::families<family::text>;

    explicit counter(int n) : _n(n) {}
    string as_string() const { return to_string(_n); }

private:
    int _n;
};

template<class T> concept has_view = requires(const T& t) { t.as_string_view(); };

int main() {
    string line = "GET /index.html";
    token method(line.as_slice(0, 3)), whole(line.as_slice());
    counter c(42);
    println("{} {} {}", method, method.length(), method == "GET");
    println("{} {}", whole.as_string().object() == line.object(), method.as_string());
    println("{} {} {}", c.length(), c.starts_with("4"), c.as_slice());
    println("{} {} {}", has_view<token>, has_view<counter>, c == string("42"));
}
```

Output:

```text
GET 3 true
true GET
2 true 42
true false true
```

## See also

- [family::text](../../family/text.md): the family, its contract and the form a function takes;
  [family::bytes](../../family/bytes.md): what `as_span()` answers
- [the mixins](../README.md)
- [string](../../string/README.md), [slice](../../slice/README.md): the classes of the library that carry it
- [string_view](../../aliases.md): the view it converts to
- [utf8, unicode, runes](../../utf8/README.md): the encoding and the properties the Unicode members stand on
