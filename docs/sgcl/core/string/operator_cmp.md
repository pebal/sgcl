[sgcl](../../README.md) › [core](../README.md) › [string](README.md)

# sgcl::operator==, operator\<=\> (sgcl::string)

```cpp
namespace sgcl {
    template<class CharT, class Traits>
    bool operator==(const basic_string<CharT, Traits>& a,                               // (1)
                    const basic_string<CharT, Traits>& b) noexcept;
    template<class CharT, class Traits>
    std::strong_ordering operator<=>(const basic_string<CharT, Traits>& a,              // (2)
                                     const basic_string<CharT, Traits>& b) noexcept;
}
```

Compare two strings by their characters.

1. Checks whether `a` and `b` hold the same characters, in four steps, each deciding when it can: the same object
   (a copy) is equal; different lengths are unequal; when both strings have their hashes computed and the hashes
   differ, they are unequal, without a character read; the characters are compared last.
2. Orders `a` and `b` by their characters, lexicographically, as `std::basic_string_view` orders them: a `char` is
   compared as an `unsigned char`, so the bytes of UTF-8 order the texts by their code points.

- (1–2) `!=`, `<`, `<=`, `>` and `>=` are made of these by the rules of C++20.

A string against a text slice, a class of the program that is a text ([family::text](../family/text.md)), a
`std::basic_string_view`, a `std::basic_string`, a literal or a pointer compares by the friends of
[mixin::text](../mixin/text/operator_cmp.md), either way round, by the characters: `name == "alice"` and
`name == first` read the characters and make no string. The string's own (1) is the more specialized candidate
for two strings, so the hash shortcut is kept. A null pointer constant is no text: `name == nullptr`, `name == 0`,
`name < NULL` and every other comparison with one do not compile
([mixin::text's (15–16)](../mixin/text/operator_cmp.md)), where they would otherwise reach the view through a null
`const CharT*` and be read as a C string.

## Parameters

| Parameter | Description |
|---|---|
| `a` | the string on the left |
| `b` | the string on the right |

## Return value

1. `true` when the characters are the same, `false` otherwise.
2. `std::strong_ordering::less`, `equal` or `greater`, as `a` comes before `b`, is equal to it, or comes after.

## Complexity

- (1) Constant when the two are the same object, differ in length, or have different hashes already computed; linear
  in the length otherwise.
- (2) Linear in the length of the shorter.

## Exceptions

None.

## Notes

The equality uses a hash only when it is there: a hash is computed when something asks for it ([hash](hash.md), a
hash container), and `==` never computes one.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    string name = "alice";
    string copy = name;
    string other("alice");
    println("{} {} {}", copy == name, other == name, other != string("bob"));
    println("{} {} {}", string("apple") < string("banana"), (string("b") <=> string("a")) > 0,
            string("é") > string("z"));

    string text = "alice and bob";
    string_slice first = text.as_slice(0, 5);
    println("{} {} {}", name == first, first == name, name < text.as_slice(10));
    println("{}", name == "alice");
}
```

Output:

```text
true true true
true true true
true true true
true
```

## See also

- [hash](hash.md): the hash of the characters, kept in the object
- [object](object.md): the identity of a string
- [mixin::text: operator==, operator\<=\>](../mixin/text/operator_cmp.md): a string against every other text
- [sgcl::string](README.md)
