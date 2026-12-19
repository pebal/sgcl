[sgcl](../../README.md) › [encoding](../README.md) › [cbor](README.md)

# sgcl::encoding::operator==, operator\<=\> (sgcl::encoding::cbor)

```cpp
friend bool operator==(const cbor& a, const cbor& b) noexcept;                         // (1)
friend bool operator==(const cbor& a, const string& b) noexcept;                       // (2)
friend bool operator==(const cbor& a, const char* b) noexcept;                         // (3)
friend bool operator==(const cbor& a, const string_slice& b) noexcept;                 // (4)
friend bool operator==(const cbor& a, const slice<char>& b) noexcept;                  // (5)
friend std::strong_ordering operator<=>(const cbor&, const string&) = delete;          // (6)
friend std::strong_ordering operator<=>(const cbor&, const string_slice&) = delete;    // (7)
friend std::strong_ordering operator<=>(const cbor&, const slice<char>&) = delete;     // (8)
friend std::strong_ordering operator<=>(const cbor&, const char*) = delete;            // (9)
```

1. Deep equality; `!=` is made from it by the compiler. Values of different kinds are never equal (1 and 1.0, a text
   and the same bytes); floats by their bits, every NaN one value; arrays element by element; maps as sets of members,
   in any order; tags by their number and content. A map made with a key given twice ([map](map.md)) has no defined
   equality: compared with another map, or as a key of one, it may be equal or not to the same value.
2. Whether `a` is a text string of the characters of `b`, in either order, `j == s` and `s == j`, `!=` too. A cbor is
   a member of [sgcl::family::text](../../core/family/text.md), whose `as_string()` gives the text of every kind;
   the comparison keeps the node's meaning, so the number 8080 is not `"8080"`.
3. The same of the characters `b` points to, up to their NUL, as `cbor(b)` reads them: `j == "8080"`.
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

- (1) Linear in the size of the values, but for the members of a map of more than 16, matched through the other
  map's keys sorted by their hashes, O(n log n) in its members; a key that is an array, a map or a tag is matched
  through the hashes of the other map's keys too. The values are walked by a stack of the comparison's own, not a
  call a level, however deep they nest.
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
    println(encoding::cbor(1) == encoding::cbor(1.0));
    println(encoding::cbor::map({{"a", 1}, {"b", 2}}) == encoding::cbor::map({{"b", 2}, {"a", 1}}));
    println(encoding::cbor(0.0) == encoding::cbor(-0.0));
    println("{} {}", encoding::cbor(8080) == "8080", encoding::cbor("8080") == string("8080"));
}
```

Output:

```text
false
true
false
false true
```

## See also

- [hash](hash.md)
- [sgcl::encoding::cbor](README.md)
