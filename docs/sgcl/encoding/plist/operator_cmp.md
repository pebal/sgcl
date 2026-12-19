[sgcl](../../README.md) › [encoding](../README.md) › [plist](README.md)

# sgcl::encoding::operator==, operator!=, operator\<=\> (sgcl::encoding::plist)

```cpp
friend bool operator==(const plist& a, const plist& b) noexcept;                        // (1)
friend bool operator==(const plist& a, const string& b) noexcept;                       // (2)
friend bool operator==(const plist& a, const char* b) noexcept;                         // (3)
friend bool operator==(const plist& a, const string_slice& b) noexcept;                 // (4)
friend bool operator==(const plist& a, const slice<char>& b) noexcept;                  // (5)
friend std::strong_ordering operator<=>(const plist&, const string&) = delete;          // (6)
friend std::strong_ordering operator<=>(const plist&, const string_slice&) = delete;    // (7)
friend std::strong_ordering operator<=>(const plist&, const slice<char>&) = delete;     // (8)
friend std::strong_ordering operator<=>(const plist&, const char*) = delete;            // (9)
```

1. Whether the two are the same kind and the same value: a dictionary's members in any order, an array's elements in
   order, two NaN reals equal. `!=` is its negation.
2. Whether `a` is a string of the characters of `b`, in either order, `j == s` and `s == j`, `!=` too. A plist is
   a member of [sgcl::family::text](../../core/family/text.md), whose `as_string()` gives the text of every kind;
   the comparison keeps the node's meaning, so the number 8080 is not `"8080"`.
3. The same of the characters `b` points to, up to their NUL, as `plist(b)` reads them: `j == "8080"`.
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
| `a`, `b` | (1) the values; (2–5) the value and the characters |

## Return value

`true` when they are the same.

## Complexity

- (1) Linear in the size of the values: a dictionary of more than 16 members is compared through an index of its keys.
- (2–5) Linear in the length of `b`.
- (6–9) None: deleted.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto a = encoding::plist::dictionary({{"x", 1}, {"y", 2}});
    auto b = encoding::plist::dictionary({{"y", 2}, {"x", 1}});
    println("{} {}", a == b, a == encoding::plist::array({1, 2}));
    println("{} {}", encoding::plist(8080) == "8080", string("8080") == encoding::plist("8080"));
}
```

Output:

```text
true false
false true
```

## See also

- [sgcl::encoding::plist](README.md)
