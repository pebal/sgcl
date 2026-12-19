[sgcl](../../README.md) › [encoding](../README.md) › [json](README.md)

# sgcl::encoding::operator==, operator\<=\> (sgcl::encoding::json)

```cpp
friend bool operator==(const json& a, const json& b) noexcept;                         // (1)
friend bool operator==(const json& a, const string& b) noexcept;                       // (2)
friend bool operator==(const json& a, const char* b) noexcept;                         // (3)
friend bool operator==(const json& a, const string_slice& b) noexcept;                 // (4)
friend bool operator==(const json& a, const slice<char>& b) noexcept;                  // (5)
friend std::strong_ordering operator<=>(const json&, const string&) = delete;          // (6)
friend std::strong_ordering operator<=>(const json&, const string_slice&) = delete;    // (7)
friend std::strong_ordering operator<=>(const json&, const slice<char>&) = delete;     // (8)
friend std::strong_ordering operator<=>(const json&, const char*) = delete;            // (9)
```

1. Whether two values are equal by value, deep; `!=` is made from it by the compiler. Two values of different
   [kinds](../json-kind.md) are never equal, and:

   - numbers by value: two integers exactly; an integer and a double as doubles (`1 == 1.0`, and an integer past
     2^53 equals the double it rounds to — what a double is written as, read back as an integer, equals it); a
     number kept as its text and another by their digits (`0.10` and `0.1`), and with an integer or a double by its
     value;
   - strings by their characters, booleans by their value, and null equals null;
   - arrays element by element, in order;
   - objects as sets of members, in any order, as JSON means them: the same keys, with equal values.
2. Whether `a` is a string of the characters of `b`, in either order, `j == s` and `s == j`, `!=` too. A json is
   a member of [sgcl::family::text](../../core/family/text.md), whose `as_string()` gives the text of every kind;
   the comparison keeps the node's meaning, so the number 8080 is not `"8080"`.
3. The same of the characters `b` points to, up to their NUL, as `json(b)` reads them: `j == "8080"`.
4. The same of the characters of a slice, `j == sl` and `sl == j`, `!=` too: a slice is text as well, and
   the comparison is the node's, as in (2) — the number 8080 is not the slice `"8080"`, null not an empty one.
5. The same of the characters of a slice of mutable characters, a `vector<char>`'s or an `array<char, N>`'s
   `as_slice()`, in either order: it is text too. Whichever text a program writes — a `string`, a literal, a slice of either kind — `==` means the node's equality.
- (6–9) Deleted: a node has no order against text. Its `as_string()` would order it by that text while `==`
  keeps the node's meaning, so `s < j`, `j > s` and the same with a slice or a literal do not compile, in
  either order. The node itself has no order either.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | (1) the values compared; (2–5) the value and the characters |

## Return value

`true` when the two values are equal.

## Complexity

- (1) Linear in the size of the values; the members of an object are found by key, linear up to 16 members and constant
  on average past them.
- (2–5) Linear in the length of `b`.
- (6–9) None: deleted.

## Exceptions

None.

## Notes

The comparison walks the two values with a stack of its own: a value deeper than any stack of calls is compared
as well. Equal values have the same [hash](hash.md).

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

template<class A, class B>
concept ordered = requires(const A& a, const B& b) { a < b; };

int main() {
    encoding::json one = 1;
    println("{} {}", one == encoding::json(1.0), one == encoding::json("1"));

    encoding::json a = encoding::json::parse(R"({"a": 1, "b": [true, null]})");
    encoding::json b = encoding::json::parse(R"({"b": [true, null], "a": 1})");
    println(a == b);
    println(encoding::json::array({1, 2}) != encoding::json::array({2, 1}));

    encoding::json big = int64_t(9007199254740993);
    println(big == encoding::json(9007199254740992.0));
    encoding::json port = 8080;
    println("{} {} {}", port == "8080", encoding::json("8080") == "8080",
            string("8080") == encoding::json("8080"));
    string_slice digits = string("8080");
    println("{} {}", port == digits, digits == encoding::json("8080"));
    println("{} {}", ordered<string, encoding::json>, ordered<encoding::json, string_slice>);
}
```

Output:

```text
true false
true
true
true
false true true
false true
false false
```

## See also

- [hash](hash.md): alike for equal values
- [type](type.md): the kind of a value
- [sgcl::encoding::json](README.md)
