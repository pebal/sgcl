[sgcl](../../README.md) › [encoding](../README.md) › [yaml](README.md)

# sgcl::encoding::operator==, operator\<=\> (sgcl::encoding::yaml)

```cpp
friend bool operator==(const yaml& a, const yaml& b) noexcept;                         // (1)
friend bool operator==(const yaml& a, const string& b) noexcept;                       // (2)
friend bool operator==(const yaml& a, const char* b) noexcept;                         // (3)
friend bool operator==(const yaml& a, const string_slice& b) noexcept;                 // (4)
friend bool operator==(const yaml& a, const slice<char>& b) noexcept;                  // (5)
friend std::strong_ordering operator<=>(const yaml&, const string&) = delete;          // (6)
friend std::strong_ordering operator<=>(const yaml&, const string_slice&) = delete;    // (7)
friend std::strong_ordering operator<=>(const yaml&, const slice<char>&) = delete;     // (8)
friend std::strong_ordering operator<=>(const yaml&, const char*) = delete;            // (9)
```

1. Deep equality; `!=` is made from it by the compiler. Nodes of different kinds are never equal (`1` and `1.0`, `1`
   and `"1"`); scalars by the value read (`0x10` is `16`, `1e1` is `10.0`, every `.nan` one value; an integer past 64
   bits by its digits, `0o` ones as `0x` ones, so `+18446744073709551616` is `018446744073709551616` and
   `0o2000000000000000000000` is `0x10000000000000000`, but a decimal is never one in `0x` or `0o`);
   strings by their characters; sequences element by element; mappings as sets of members, in any order; the tags alike.
2. Whether `a` is a string with no tag of the characters of `b`, in either order, `j == s` and `s == j`, `!=` too. A
   yaml is a member of [sgcl::family::text](../../core/family/text.md), whose `as_string()` gives the text of every
   kind; the comparison keeps the node's meaning, so the number 8080 is not `"8080"`.
3. The same of the characters `b` points to, up to their NUL, as `yaml(b)` reads them: `j == "8080"`.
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
| `a`, `b` | (1) the nodes; (2–5) the node and the characters |

## Return value

`true` when they are equal.

## Complexity

- (1) Linear in the size of the nodes: a mapping's key is matched with the keys of the other of its hash, each compared
  once, however deep keys hold keys.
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
    auto p = [](const char* t) { return encoding::yaml::parse(t).value(); };
    println("{} {} {} {}", p("0x10") == p("16"), p("1") == p("1.0"),
            p("{a: 1, b: 2}") == p("{b: 2, a: 1}"), p("x") == p("'x'"));
    auto c = p("{port: 8080, host: db, id: !t db}");
    println("{} {} {}", c["port"] == "8080", c["host"] == "db", c["id"] == "db");
}
```

Output:

```text
true false true true
false true false
```

## See also

- [hash](hash.md)
- [sgcl::encoding::yaml](README.md)
