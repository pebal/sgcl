[sgcl](../../README.md) › [encoding](../README.md) › [toml](README.md)

# sgcl::encoding::operator==, operator\<=\> (sgcl::encoding::toml)

```cpp
friend bool operator==(const toml& a, const toml& b) noexcept;                         // (1)
friend bool operator==(const toml& a, const string& b) noexcept;                       // (2)
friend bool operator==(const toml& a, const char* b) noexcept;                         // (3)
friend bool operator==(const toml& a, const string_slice& b) noexcept;                 // (4)
friend bool operator==(const toml& a, const slice<char>& b) noexcept;                  // (5)
friend std::strong_ordering operator<=>(const toml&, const string&) = delete;          // (6)
friend std::strong_ordering operator<=>(const toml&, const string_slice&) = delete;    // (7)
friend std::strong_ordering operator<=>(const toml&, const slice<char>&) = delete;     // (8)
friend std::strong_ordering operator<=>(const toml&, const char*) = delete;            // (9)
```

1. Deep equality; `!=` is made from it by the compiler. Values of different kinds are never equal (`1` and `1.0`, an
   offset and a local date-time); scalars by the value read (`0x10` is `16`, `1e1` is `10.0`, `0.0` is `-0.0`, every
   `nan` one value, an offset date-time by its instant, a local one by its fields); strings by their characters; arrays
   element by element; tables as sets of members, in any order.
2. Whether `a` is a string of the characters of `b`, in either order, `j == s` and `s == j`, `!=` too. A toml is
   a member of [sgcl::family::text](../../core/family/text.md), whose `as_string()` gives the text of every kind;
   the comparison keeps the node's meaning, so the number 8080 is not `"8080"`.
3. The same of the characters `b` points to, up to their NUL, as `toml(b)` reads them: `j == "8080"`.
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

`true` when they are equal.

## Complexity

- (1) Linear in the size of the values.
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
    auto p = [](const char* t) { return encoding::toml::parse(t).value(); };
    println("{} {} {} {}", p("a = 0x10") == p("a = 16"), p("a = 1") == p("a = 1.0"),
            p("a = 1979-05-27T07:32:00-08:00") == p("a = 1979-05-27T15:32:00Z"),
            p("a = 1\nb = 2") == p("b = 2\na = 1"));
    auto c = p("port = 8080\nhost = 'db'");
    println("{} {} {}", c["port"] == "8080", c["host"] == "db", string("db") == c["host"]);
}
```

Output:

```text
true false true true
false true true
```

## See also

- [hash](hash.md)
- [sgcl::encoding::toml](README.md)
