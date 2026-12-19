[sgcl](../../../README.md) › [core](../../README.md) › [mixin](../README.md) › [text](README.md)

# sgcl::mixin::operator==, operator\<=\> (sgcl::mixin::text)

```cpp
template<class B> requires std::same_as<B, D>
friend bool operator==(const B& a, const B& b) noexcept(/* see below */);                              // (1)
template<class B> requires std::same_as<B, D>
friend std::strong_ordering operator<=>(const B& a, const B& b) noexcept(/* see below */);             // (2)
template<class B>
friend bool operator==(const D& a, const B& b) noexcept(/* see below */);                              // (3)
template<class B>
friend std::strong_ordering operator<=>(const D& a, const B& b) noexcept(/* see below */);             // (4)
friend bool operator==(const D& a, view_type s) noexcept(/* see below */);                             // (5)
friend std::strong_ordering operator<=>(const D& a, view_type s) noexcept(/* see below */);            // (6)
template<size_t N>
friend bool operator==(const D& a, const CharT (&s)[N]) noexcept(/* see below */);                     // (7)
template<size_t N>
friend std::strong_ordering operator<=>(const D& a, const CharT (&s)[N]) noexcept(/* see below */);    // (8)
template<class P> requires std::same_as<P, const CharT*> || std::same_as<P, CharT*>
friend bool operator==(const D& a, P s) noexcept(/* see below */);                                     // (9)
template<class P> requires std::same_as<P, const CharT*> || std::same_as<P, CharT*>
friend std::strong_ordering operator<=>(const D& a, P s) noexcept(/* see below */);                    // (10)
template<class A>
friend bool operator==(const D& a,                                                                     // (11)
                       const std::basic_string<CharT, Traits, A>& s) noexcept(/* see below */);
template<class A>
friend std::strong_ordering operator<=>(const D& a,                                                    // (12)
                                        const std::basic_string<CharT, Traits, A>& s)
    noexcept(/* see below */);
template<class B> requires std::same_as<B, text>
friend constexpr bool operator==(const B&, const B&) noexcept;                                         // (13)
template<class B> requires std::same_as<B, text>
friend constexpr std::strong_ordering operator<=>(const B&, const B&) noexcept;                        // (14)
friend bool operator==(const D& a, std::nullptr_t) = delete;                                           // (15)
friend std::strong_ordering operator<=>(const D& a, std::nullptr_t) = delete;                          // (16)
```

Compare a text of the family — a string, a text slice, a class of the program that derives the provider — with
another text by the characters, as `std::basic_string_view`'s `==` and `<=>` do: `Traits::compare` over the
shorter length, then the shorter text first, so that a `char` is compared as an `unsigned char` and the bytes of
UTF-8 order the texts by their code points.

- (1), (2) Two objects of the class, each read as the provider reads its text (`as_string_view()`, else the own
  `as_slice()`, else the string `as_string()` builds). A template of the class's own type, so that the class's
  own operator, where it has one, is the better candidate and wins: a `string`'s own `==` with its hash shortcut
  ([string: operator==](../../string/operator_cmp.md)); a slice of characters, which has none of its own, and a
  class of the program without one get these.
- (3), (4) The class with another text of the same `CharT` — for `char`, any other member of
  [family::text](../../family/text.md), the other object read over the contract (`string == name`, `name ==
  string_slice`, a class against a class); for a wide character type, which has no family, a class that derives
  `mixin::text` of that type (`u16string == slice<const char16_t>`). Take part only for a `B` that is such a
  text and not `D`, so that each pair has one candidate and the reversed form of the other class's
  provider loses to it.
- (5), (6) With the view `s`, a `basic_string_view` (the standard's; `string_view` for `char`).
- (7), (8) With the characters of an array, a literal, up to its first NUL or its end, never past it.
- (9), (10) With the characters at the pointer `s`, up to their NUL.
- (11), (12) With a `std::basic_string`, an exact match of its own: a `std::string` converts to a view, to a
  string and to a text slice alike, and would otherwise have more than one operator to choose from.
- (13), (14) Two provider subobjects, always equal: what the defaulted `==` or `<=>` of a class of the program
  compares its base by, so that `bool operator==(const name&) const = default;` works beside the provider and
  compares the class's own members.
- (15), (16) Deleted: `a == nullptr` does not compile, nor do `a == 0`, `a == NULL`, `a != nullptr`, `nullptr == a`,
  `a <=> nullptr`, `a < 0` and every other comparison with a null pointer constant, rewritten to these, which would
  otherwise reach (5) or (6) through a null `const CharT*` and be read as a C string.

The operators are friends on `D`, found by argument-dependent lookup: an exact match on the object, so that a
literal does not also convert to `D` and tie. `!=`, `<`, `<=`, `>`, `>=` and the reversed forms (`"abc" ==
s`, `view == s`) are C++20's rewrites of these. Nothing compares across character types (`string == u16string`
does not compile), nor with a type that has the methods of a text and declares no family.

## Parameters

| Parameter | Description |
|---|---|
| `a` | the string, the text slice or the class's object |
| `b` | the other object of the class (1–2), or the other text of the family (3–4) |
| `s` | the view, the array, the pointer or the `std::basic_string` to compare with |

## Return value

- (1), (3), (5), (7), (9), (11), (13) `true` when the two texts have the same characters, `false` otherwise.
- (2), (4), (6), (8), (10), (12), (14) The order of the two texts: by `Traits::compare` over the shorter length,
  then the shorter text first.

## Complexity

Linear in the length of the shorter text; (13–14) constant.

## Exceptions

None for a string, a text slice and a class with `as_string_view()` or an own `as_slice()` on the class's side,
where the operator is `noexcept`; what the class's `as_string()` throws for a text built on each call, the
operator `noexcept` when that `as_string()` is. With another member of the family (3–4) also what the other's
form the provider reads throws — its `as_string_view()` never; else its `as_slice()`, the class's own or the
provider's, which builds a string of a text built on each call; else its `as_string()` — the operator `noexcept`
where the forms read on both sides are.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <string>

using namespace sgcl;

// A text of the program: compared with a string, a slice, a literal and
// another object of its own class by the provider's friends
class name
: public mixin::text<name> {
public:
    using families = sgcl::families<family::text>;

    explicit name(string_view s) { s.copy(_chars, sizeof _chars - 1); }
    string_view as_string_view() const noexcept { return _chars; }

private:
    char _chars[16] = {};
};

int main() {
    string s = "kot";
    const char* other = "pies";
    println("{} {} {}", s == "kot", "kot" == s, s != other);
    println("{} {} {}", s < "kotek", s > other, s >= string_view("kot"));

    string_slice tail = string("mały kot").as_slice(6);
    println("{} {}", tail == "kot", (tail <=> "kos") > 0);

    std::string built = "kot";
    println("{} {} {}", s == built, tail == built, built < s);

    name n("kot"), m("pies");
    println("{} {} {} {}", n == s, s == n, tail == n, n < m);
}
```

Output:

```text
true true true
true false true
true true
true true false
true true true true
```

## See also

- [compare](compare.md): the same comparison as an `int`, of a part of the text
- [equal_fold](equal_fold.md): the same letters in either case
- [string: operator==, operator\<=\>](../../string/operator_cmp.md): two strings, with the hash shortcut
- [sgcl::mixin::text\<D, CharT, Traits\>](README.md)
